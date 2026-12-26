"""GM-08B: account for actual D3D12 slot turnover, shared heaps and staging separately."""

import argparse
import copy
import re
import secrets
from pathlib import Path

import check_gpu_memory as gm
import gpu_sync as gs
from check_gpu_memory import require, Sum

TEST = "TestTransientRetention"
CASES = ("large", "small", "zero", "mixed")
MODES = ("detail", "verify")
WORDS = dict(large=65536, small=1024, zero=0, sweep=0)
EXTENT = 65536 + 64
BLOCK = "d3d12ma-alias-block"
BINDING = "d3d12ma-alias-binding"
PERSISTENT = "d3d12ma-resource"
PAGE = "d3d12ma-slot-upload-page"
TEMP = "d3d12ma-slot-upload-temporary"


def configuration(exe, case, mode, run):
    args = [str(exe), "--backend", "d3d12", "--test", TEST, "--headless", "1", "--report", "report.json"]
    env = dict(
        CASCADED_EDITOR="0",
        CASCADED_TEST_OFFSCREEN="1",
        CASCADED_GPU_MEMORY_RUN=run,
        CASCADED_GPU_MEMORY_BACKEND="d3d12",
        CASCADED_RETENTION_CASE=case,
        CASCADED_RETENTION_MODE=mode,
    )
    if mode == "detail":
        env.update(CASCADED_GPU_MEMORY_REPORT="memory.json", CASCADED_GPU_MEMORY_STATS="1")
    return dict(
        schema=1, poolFormat=2, uploadPacking=1, earlyRetirement=1,
        backend="d3d12",
        test=TEST,
        run=run,
        case=case,
        mode=mode,
        enabled=mode == "detail",
        command=args,
        environment=env,
        timeoutSeconds=180,
        logLimit=32 << 20,
        exit=0,
    )


def capture(folder, case, mode):
    c = configuration(gs.EXE, case, mode, secrets.token_hex(16))
    c["exit"] = None
    print("capturing", folder, flush=True)
    try:
        with gm.child_config(c["environment"]):
            gm.regression.execute(c["command"], folder, c["timeoutSeconds"], c["logLimit"], quiet=True)
        c["exit"] = 0
        gm.regression.check_report(folder / "report.json", [TEST])
    except Exception as exc:
        c["error"] = str(exc)
        if m := re.search(r"process exit (\d+)", str(exc)):
            c["exit"] = int(m[1])
        raise
    finally:
        gm.write(folder / "config.json" if folder.is_dir() else folder.with_suffix(".json"), c)


def graphs(case):
    kinds = ["large", "small", "zero", "large"] * 2 if case == "mixed" else [case]
    return [k for k in kinds + ["sweep"] for _ in range(4)]


def phases(case, verify):
    yield "baseline"
    yield "ready"
    for i, kind in enumerate(graphs(case), 1):
        if i == len(graphs(case)) - 3:
            yield "drained"
        for step in ["submitted", "released", "completed"] + (["verified"] if verify else []):
            yield f"{i}.{kind}.{step}"
    yield "swept"
    yield "end"


def check_run(folder, case, mode, legacy=False, exclusive=False, pre_retirement=False):
    detail = mode == "detail"
    c, report, samples, log = gm.inputs(folder, snapshots=detail)
    require((folder / "memory.json").is_file() == detail, "unexpected snapshot mode")
    expected = configuration(c["command"][0], case, mode, c["run"])
    historical = legacy or exclusive or pre_retirement
    if historical:
        del expected["earlyRetirement"]
    require(all(("storageRetired" in slot) == (not historical) for s in samples for slot in s["contexts"]),
            "wrong storage retirement format")
    if legacy or exclusive:
        del expected["uploadPacking"]
    if legacy:
        del expected["poolFormat"]
        require(all(not {"poolFormat", "persistentPages", "bufferGeneration", "bufferPooling"}.intersection(s)
                    and all("retainedSlices" not in slot for slot in s["contexts"]) for s in samples),
                "mixed retention formats")
    require(
        c == expected
        and type(c["exit"]) is int
        and re.fullmatch("[a-f0-9]{32}", c["run"]),
        "configuration or exit (historical captures require --offline with the matching historical format)",
    )
    return c, report, samples, log


def checksum(i, count):
    h = 14695981039346656037
    for j in range(EXTENT):
        word = i * 100000 + j + 17 if j < (count or 1024) else 0xF0000000 + i
        h = ((h ^ word) * 1099511628211) & gm.MAX
    return h


def trace(c, log):
    verify = c["mode"] == "verify"
    case = c["case"]
    actual = [x for x in log.splitlines() if x.startswith("[retention]")]
    expected = list(phases(case, verify))
    if len(actual) != len(expected):
        tags = [line.partition(" phase=")[2].partition(" ")[0] for line in actual]
        first = next(
            (i for i, (a, b) in enumerate(zip(tags, expected)) if a != b), min(len(tags), len(expected))
        )
        raise ValueError(
            f"{case} {c['run']} missing or extra phase at {first}: expected {expected[first : first + 1]}, got {tags[first : first + 1]}"
        )
    timeline = []
    generation = None
    last = 0
    for phase, line in zip(expected, actual):
        head = f"[retention] v=1 run={c['run']} case={case} mode={c['mode']} phase={phase}"
        suffix = ""
        if phase == "ready":
            suffix = f" words={EXTENT}"
        elif phase == "end":
            suffix = f" graphs={len(graphs(case))} expired=1"
        elif "." in phase:
            index, kind, stage = phase.split(".")
            i = int(index)
            count = WORDS[kind]
            if stage == "submitted":
                fields = gm.fields(line)
                point, gen, n = (int(fields[k]) for k in ("direct", "generation", "submissions"))
                if generation is None:
                    generation = gen
                require(
                    0 < gen == generation and last < point < gm.MAX and n > 0,
                    phase + " invalid graph generation, signal or submissions",
                )
                last = point
                suffix = (
                    f" input={count} output={EXTENT} sentinel={0xF0000000 + i} deferred=1 submissions={n} presented=0"
                    f" submittedMask=1 signaledMask=1 sameOwner=1 generation={gen} direct={point} status=success"
                )
                timeline.append(dict(index=i, kind=kind, submissions=n, point=point, generation=gen))
            elif stage == "completed":
                suffix = f" generation={generation} direct={last} wait=complete"
            elif stage == "verified":
                suffix = f" words={EXTENT} hash={checksum(i, count)}"
        require(line == head + suffix, f"{phase} command, phase or content mismatch: {line}")
    return timeline


def fingerprint(folder):
    return {p.relative_to(folder).as_posix(): gs.sha(p) for p in sorted(folder.rglob("*")) if p.is_file()}


def collect(root):
    gs.manifest(root)
    build = gm.read(root / "build.json")
    build["binaries"]["TestGraphSync.slang"] = gs.sha(
        gm.ROOT / "Test/Fixtures/GraphKernels/TestGraphSync.slang"
    )
    build["binaries"]["D3D12MArd.dll"] = gs.sha(gs.EXE.with_name("D3D12MArd.dll"))
    build["cases"] = {}
    for case in CASES:
        for mode in MODES:
            name = case + "-" + mode
            folder = root / name
            capture(folder, case, mode)
            build["cases"][name] = fingerprint(folder)
            gm.write(root / "build.json", build)


def contexts(s):
    return {x["slot"]: x for x in s["contexts"]}


def source(s, key, field):
    return Sum(s["events"], field, source=key)


def inventory(s, held):
    """Only current physical allocations contribute to live memory."""
    phase = s["phase"]
    rows = s["groups"]
    domain = {(x["allocator"], x["domain"]): x for x in s["domains"]}
    purposes = {BLOCK: "graph", BINDING: "graph", PERSISTENT: "buffer", PAGE: "upload", TEMP: "upload"}
    require(
        all(not x["direct"] and purposes.get(x["source"]) == x["purpose"] for x in rows + s["events"]),
        phase + " unknown owner",
    )
    expected = {
        PERSISTENT: (int(held), Sum(rows, "allocated", source=PERSISTENT)),
        BLOCK: (0, 0),
        BINDING: (0, 0),
        PAGE: (0, 0),
        TEMP: (0, 0),
    }
    require(Sum(rows, "requested", source=PERSISTENT) == int(held) * EXTENT * 4, phase + " persistent bytes")
    slots = contexts(s)
    # Only detailed D3D12 snapshots with known ranges reach this fixture.
    for d in domain.values():
        require(
            not d["rangeReason"] and d["freeBytes"] <= d["ranges"] * d["largest"],
            f"{phase} {d['allocator']}/{d['domain']} impossible free range maximum",
        )

    def total(key, n, b):
        a, z = expected[key]
        expected[key] = (a + n, z + b)

    for slot, ctx in slots.items():
        cy = ctx["current"]
        retired = ctx.get("storageRetired", False)
        live_temp_bytes = 0 if retired else cy["temporaryBytes"]
        require(
            ctx["temporaryBytes"] == live_temp_bytes, f"{phase} slot {slot} inconsistent temporary bytes"
        )
        if not retired:
            total(BLOCK, cy["aliasAllocations"], cy["aliasBytes"])
            total(BINDING, cy["aliasBindings"], 0)
        total(PAGE, ctx["pages"], ctx["capacity"])
        own = [domain[f"slot-{slot}", k] for k in ("local", "non-local")]
        # A logical upload range can share its backing allocation. Read the
        # physical inventory from D3D12MA, then reconcile it with the ledger.
        temporary = Sum(own, "allocations") - ctx["pages"]
        total(TEMP, temporary, live_temp_bytes)
        require(
            0 <= temporary <= cy["temporaryRequests"]
            and bool(temporary) == (not retired and bool(cy["temporaryRequests"])) == bool(live_temp_bytes)
            and Sum(own, "allocated") == ctx["capacity"] + live_temp_bytes,
            f"{phase} slot {slot} staging reconciliation",
        )
    for key, (n, b) in expected.items():
        require(
            source(s, key, "created") - source(s, key, "released") == n
            and Sum(rows, "objects" if key == BINDING else "allocations", source=key) == n
            and Sum(rows, "allocated", source=key) == b,
            phase + " live " + key,
        )
    require(
        Sum(rows, "requested", source=BINDING) == sum(x["current"]["aliasRequested"] for x in slots.values()
                                                     if not x.get("storageRetired", False)),
        phase + " logical binding requests",
    )
    for segment in ("local", "non-local"):
        main = domain["main", segment]
        for field in ("allocated", "allocations"):
            non_slot = sum(Sum(rows, field, source=k, domain=segment) for k in (BLOCK, PERSISTENT))
            uploads = sum(Sum(rows, field, source=k, domain=segment) for k in (PAGE, TEMP))
            require(
                main[field] == non_slot and Sum(s["domains"], field, domain=segment) == non_slot + uploads,
                f"{phase} main/{segment} {field} attribution",
            )
    return expected


def stable(a, b):
    for k in ("events", "groups", "domains"):
        require(a[k] == b[k], b["phase"] + " unexpected " + k + " mutation")
    require(contexts(a).keys() == contexts(b).keys(), b["phase"] + " missing context")
    for slot, ctx in contexts(a).items():
        other = contexts(b)[slot]
        require(
            dict(ctx, state=other["state"]) == other
            and (
                ctx["state"] == other["state"] or (ctx["state"], other["state"]) == ("submitted", "completed")
            ),
            f"{b['phase']} slot {slot} changed without acquisition",
        )


def turnover(a, b, early):
    before, after = contexts(a), contexts(b)
    require(before.keys() == after.keys(), b["phase"] + " missing context")
    if early:
        changed = [slot for slot, ctx in before.items() if ctx["current"]["sequence"] != after[slot]["current"]["sequence"]]
    else:
        changed = [slot for slot in before if before[slot] != after[slot]]
    require(len(changed) == 1, b["phase"] + " expected one acquired context")
    slot = changed[0]
    old = before[slot]["current"]
    ctx = after[slot]
    new = ctx["current"]
    require(
        ctx["state"] in ("submitted", "completed")
        and ctx["previous"] == old
        and before[slot]["state"] in ("idle", "completed")
        and new["sequence"] == 1 + max(x["current"]["sequence"] for x in before.values()),
        f"{b['phase']} slot {slot} invalid previous or current cycle",
    )
    retired = [old]
    if early:
        require(not ctx["storageRetired"], b["phase"] + " new recording marked retired")
        retired = []
        for other, prev in before.items():
            current = after[other]
            used = bool(prev["current"]["sequence"])
            if other != slot:
                # Each graph in this fixture waits its own points before the next one issues.
                # Idle cache capacity can change only at a proven pressure event (tested separately).
                expected = dict(prev, storageRetired=used, temporaryBytes=0)
                require(current == expected, f"{b['phase']} slot {other} off-slot retirement or history")
            if used and not prev["storageRetired"]:
                require(prev["state"] == "completed", f"{b['phase']} slot {other} incomplete retirement")
                retired.append(prev["current"])
    for key, count, field, size in [
        (BLOCK, "aliasAllocations", "allocated", "aliasBytes"),
        (BINDING, "aliasBindings", "requested", "aliasRequested"),
    ]:
        for prop, expected in (("created", new[count]), ("released", sum(s[count] for s in retired)), (field, new[size])):
            require(
                source(b, key, prop) - source(a, key, prop) == expected,
                f"{b['phase']} slot {slot} {key} {prop} expected {expected}",
            )
    return slot, old, new, sum(s["aliasBytes"] for s in retired)


def shape(cy, kind, phase, packed, submitted, previous, slot):
    count = WORDS[kind]
    require(
        cy["aliasUnknown"] == cy["aliasUnreferenced"] == cy["aliasReusedBindings"] == 0,
        phase + " ambiguous bindings",
    )
    require(
        cy["requests"] == (3 if count else 1) and cy["payload"] == (EXTENT + count + int(bool(count))) * 4,
        phase + " upload payload",
    )
    # The output sentinel and (large only) input are separate oversize uploads.
    # The small input and the reflected increment fit in one retained page.
    page = 65536
    oversize = [n * 4 for n in (EXTENT, count) if n * 4 > page]
    resident_input = count * 4 if count * 4 <= page else 0
    constant = (4 if packed else page) if count else 0
    occupied = constant + resident_input
    pages = (occupied + page - 1) // page
    cached = contexts(previous)[slot]["pages"]
    require(
        cy["pagesUsed"] == pages and cy["occupied"] == occupied
        and cy["reusedPages"] == min(cached, pages)
        and cy["createdPages"] == max(0, pages - cached)
        and contexts(submitted)[slot]["pages"] == max(cached, pages),
        phase + " resident upload ranges",
    )
    require(
        cy["temporaryRequests"] == len(oversize) and cy["temporaryRequested"] == sum(oversize)
        and cy["temporaryBytes"] >= sum(oversize)
        and Sum(submitted["domains"], "allocations", allocator=f"slot-{slot}") == max(cached, pages) + len(oversize),
        phase + " oversize upload ranges",
    )
    require(
        cy["aliasBindings"] == (2 if count else 0)
        and cy["aliasAllocations"] == int(bool(count))
        and cy["aliasRequested"] == (4 * count + 256 if count else 0)
        and bool(cy["aliasVirtualBytes"]) == bool(count),
        phase + " unexpected aliases",
    )
    # Input and padded constants coexist at dispatch. Each needs its own aligned range.
    physical = ((count * 4 + 65535) // 65536 + 1) * 65536 if count else 0
    require(cy["aliasBytes"] == physical, phase + " unexpected physical request")
    return {
        k: cy[k]
        for k in ("aliasAllocations", "aliasBytes", "aliasRequested", "aliasBindings", "aliasVirtualBytes")
    }


def main_heap(s):
    return next(d for d in s["domains"] if d["allocator"] == "main" and d["domain"] == "local")


def reconcile(case, samples, timeline, packed, early):
    by_phase = {s["phase"]: s for s in samples}
    ready = by_phase["ready"]
    cap = main_heap(ready)["capacity"]
    held_groups = [g for g in ready["groups"] if g["source"] == PERSISTENT]
    require(
        len(held_groups) == 1 and held_groups[0]["allocated"] and not held_groups[0]["dedicated"],
        "missing persistent heap anchor",
    )
    for s in samples:
        phase = s["phase"]
        held = phase not in ("baseline", "end")
        live = inventory(s, held)
        require(
            source(s, PERSISTENT, "created") == int(phase != "baseline")
            and source(s, PERSISTENT, "released") == int(phase == "end"),
            phase + " changed anchor lifetime",
        )
        if phase in ("ready", "baseline"):
            require(
                not s["contexts"]
                or all(not ctx["pages"] and not ctx["temporaryBytes"] for ctx in s["contexts"]),
                phase + " unexpected staging",
            )
            require(
                not source(s, BLOCK, "created") and not source(s, BINDING, "created"),
                phase + " early aliases",
            )
        if held:
            require(
                [g for g in s["groups"] if g["source"] == PERSISTENT] == held_groups
                and main_heap(s)["blocks"] == 1
                and main_heap(s)["capacity"] == cap,
                phase + " no unique continuously anchored heap",
            )
        for row in s["groups"]:
            if row["source"] in (PERSISTENT, BLOCK, BINDING):
                require(
                    row["domain"] == "local" and row["alignment"] == 65536, phase + " incompatible demand"
                )
        if phase in ("ready", "baseline", "end"):
            require(live[BLOCK] == (0, 0) and live[BINDING] == (0, 0), phase + " unexpected aliases")
    require(
        contexts(samples[0]) == contexts(ready)
        and all(not x["current"]["sequence"] for x in ready["contexts"]),
        "nonempty initial slot history",
    )
    prior = ready
    cohort = set()
    actual = set()
    shapes = {}
    ledger = []
    for info in timeline:
        i, kind = info["index"], info["kind"]
        if i == len(timeline) - 3:
            stable(prior, by_phase["drained"])
            prior = by_phase["drained"]
        tag = f"{i}.{kind}"
        submitted, released, completed = [
            by_phase[tag + "." + p] for p in ("submitted", "released", "completed")
        ]
        slot, old, new, expected_return = turnover(prior, submitted, early)
        current = shape(new, kind, tag, packed, submitted, prior, slot)
        key = kind if kind != "sweep" else "zero"
        require(shapes.setdefault(key, current) == current, tag + " shape changed")
        require(slot not in cohort, tag + " repeated slot in cohort")
        cohort.add(slot)
        if i % 4 == 0:
            if not actual:
                actual = cohort.copy()
            require(actual == cohort and len(actual) == 4, tag + " different slot cohort")
            cohort.clear()
        stable(submitted, released)
        stable(released, completed)

        def at(s):
            return contexts(s)[slot]

        require(at(completed)["state"] == "completed", tag + " completion not observed")
        # Account for the old allocation by inventory change, not cumulative created bytes.
        prior_bytes = Sum(prior["groups"], "allocated", source=BLOCK)
        live_bytes = Sum(completed["groups"], "allocated", source=BLOCK)
        retired = prior_bytes + new["aliasBytes"] - live_bytes
        require(retired == expected_return, tag + " physical balance mismatch")
        ledger.append(
            {
                **info,
                "slot": slot,
                "sequence": new["sequence"],
                "previous": old["sequence"],
                "afterSubmit": at(submitted)["state"],
                "afterRelease": at(released)["state"],
                "afterPoint": at(completed)["state"],
                "retiredBytesDerived": retired,
                "aliasBytes": new["aliasBytes"],
                "allSlotsAliasBytes": live_bytes,
                "retainedUploadPageCapacity": at(completed)["capacity"],
                "temporaryUploadBytes": new["temporaryBytes"],
                "main": main_heap(completed),
            }
        )
        prior = completed
    stable(prior, by_phase["swept"])
    end = by_phase["end"]
    for key in (BLOCK, BINDING, PAGE, TEMP):
        require(
            [e for e in prior["events"] if e["source"] == key]
            == [e for e in end["events"] if e["source"] == key],
            "end changed " + key,
        )
    require(
        contexts(end) == contexts(prior) and source(end, BLOCK, "created") == source(end, BLOCK, "released"),
        "tail did not recover",
    )
    return dict(
        shapes=shapes,
        slots=sorted(actual),
        graphs=ledger,
        heapCapacity=cap,
        physicalCreated=source(end, BLOCK, "created"),
        physicalReleased=source(end, BLOCK, "released"),
        milestones={
            p: dict(domains=by_phase[p]["domains"], groups=by_phase[p]["groups"])
            for p in ("ready", "drained", "swept", "end")
        },
        coverage=end["gaps"],
    )


def evaluate(case, mode, raw):
    c, report, samples, log = raw
    require(type(c["exit"]) is int and c["exit"] == 0, "outer exit")
    gm.regression.check_records(report, [TEST])
    timeline = trace(c, log)
    if mode == "verify":
        require(not samples, "unexpected detailed data in content run")
        return timeline, None
    gm.check_samples(c, samples, phases=list(phases(case, False)))
    return timeline, reconcile(case, samples, timeline, "uploadPacking" in c, "earlyRetirement" in c)


def controls(detail, verify):
    """Mutate the loaded evidence, bypassing file hashes, and check the actual rejection."""
    rejected = []

    def reject(label, reason, change, content=False):
        raw = list(copy.deepcopy(verify if content else detail))
        samples = {s["phase"]: s for s in raw[2]}
        change(raw, samples)
        try:
            evaluate("mixed", "verify" if content else "detail", raw)
        except ValueError as exc:
            require(reason in str(exc), f"{label} rejected for unrelated reason: {exc}")
            rejected.append(label)
            return
        raise ValueError("accepted " + label)

    def bad_line(before, after):
        def change(raw, _):
            require(before in raw[3], "no target for log mutation")
            raw[3] = raw[3].replace(before, after, 1)

        return change

    first = gm.fields(next(x for x in detail[3].splitlines() if " phase=1.large.submitted " in x))
    signal = first["direct"]
    reject("empty signal", "invalid graph", bad_line(f" direct={signal} ", " direct=0 "))
    reject("wrong wait", "completed", bad_line(f" direct={signal} wait=", f" direct={signal + 1} wait="))
    reject(
        "skipped submit",
        "invalid graph",
        bad_line(f" submissions={first['submissions']} ", " submissions=0 "),
    )
    reject("wrong owner", "submitted command", bad_line(" sameOwner=1 ", " sameOwner=0 "))
    reject(
        "wrong graph generation",
        "invalid graph",
        bad_line(f" generation={first['generation']} ", " generation=0 "),
    )
    reject("output mismatch", "verified command", bad_line(" hash=", " hash=9"), True)
    reject("inner exit", "unsuccessful", lambda r, _: r[1][0].update(exit_code=1))
    reject("outer exit", "outer exit", lambda r, _: r[0].update(exit=1))
    reject("missing sample", "phase index", lambda r, _: r[2].pop(9))
    reject(
        "wrong instance generation",
        "instance/generation",
        lambda _, s: s["ready"].update(generation=s["ready"]["generation"] + 1),
    )
    reject("wrong run", "instance/generation", lambda _, s: s["ready"].update(run="another"))

    def wrong_slot(_, s):
        # Keep global usage identical while moving a live cycle to a second context.
        rows = s["2.large.submitted"]["contexts"]
        first, second = sorted(
            (r for r in rows if r["current"]["sequence"]), key=lambda r: r["current"]["sequence"]
        )
        first["slot"], second["slot"] = second["slot"], first["slot"]

    reject("wrong slot", "staging reconciliation" if "earlyRetirement" in detail[0] else "one acquired context", wrong_slot)

    def stale(_, s):
        ctx = max(s["5.small.submitted"]["contexts"], key=lambda x: x["current"]["sequence"])
        ctx["previous"]["aliasBytes"] += 65536

    reject("wrong prior cycle", "invalid previous", stale)

    def hide_release(_, s):
        for e in s["17.large.submitted"]["events"]:
            if e["source"] == BLOCK:
                e["released"] -= 1

    reject("missing same-size release", "live d3d12ma-alias-block", hide_release)

    def move_cost(_, s):
        d = s["4.large.completed"]["domains"]
        main = main_heap(s["4.large.completed"])
        upload = next(x for x in d if x["allocator"].startswith("slot-") and x["domain"] == "local")
        # Swap entire rows so segment totals, range checks and capacity equations still pass.
        main["allocator"], upload["allocator"] = upload["allocator"], main["allocator"]

    reject("misattributed main heap", "staging reconciliation", move_cost)

    def duplicate(_, s):
        d = main_heap(s["1.large.submitted"])
        d["allocated"] += 65536
        d["capacity"] += 65536

    reject("double counted heap", "inventory", duplicate)

    def spurious(_, s):
        for e in s["9.zero.submitted"]["events"]:
            if e["source"] == BLOCK:
                e["created"] += 1
        # Propagate the cumulative increment so monotonicity alone cannot catch it.
        for snap in list(s.values())[list(s).index("9.zero.submitted") + 1 :]:
            for e in snap["events"]:
                if e["source"] == BLOCK:
                    e["created"] += 1

    reject("zero graph allocation", "live d3d12ma-alias-block", spurious)

    def skipped(_, s):
        latest = max(s["36.sweep.submitted"]["contexts"], key=lambda x: x["current"]["sequence"])
        for phase in ("36.sweep.submitted", "36.sweep.released", "36.sweep.completed", "swept", "end"):
            contexts(s[phase])[latest["slot"]]["current"]["sequence"] += 1

    reject("cycle gap", "36.sweep.submitted slot", skipped)

    def bad_temporary(_, s):
        latest = max(s["1.large.submitted"]["contexts"], key=lambda x: x["current"]["sequence"])
        latest["temporaryBytes"] += 1

    reject("contradictory upload bytes", "inconsistent temporary bytes", bad_temporary)
    if "earlyRetirement" in detail[0]:
        def premature_return(_, snapshots):
            current = max(snapshots["1.large.completed"]["contexts"], key=lambda row: row["current"]["sequence"])
            current["storageRetired"] = True

        def hide_early_return(_, snapshots):
            previous = next(row for row in snapshots["2.large.submitted"]["contexts"] if row["storageRetired"])
            previous["storageRetired"] = False

        reject("return before maintenance", "invalid retired slot", premature_return)
        reject("history reported as still live", "inconsistent temporary bytes", hide_early_return)
    if "uploadPacking" in detail[0]:
        def corrupt_staging(field, value):
            def change(_, s):
                latest = max(s["5.small.submitted"]["contexts"], key=lambda x: x["current"]["sequence"])
                latest["current"][field] = value
            return change

        reject("constant page padding", "resident upload ranges", corrupt_staging("occupied", 65536))
        reject("duplicated overflow request", "oversize upload ranges", corrupt_staging("temporaryRequests", 2))
    reject(
        "impossible free range",
        "impossible free range maximum",
        lambda _, s: main_heap(s["ready"]).update(largest=1),
    )
    return rejected


def summarize(root, legacy=False, exclusive=False, pre_retirement=False):
    build = gm.read(root / "build.json")
    names = {c + "-" + m for c in CASES for m in MODES}
    require(
        build["version"] == 1
        and set(build["cases"]) == names
        and re.fullmatch("[a-f0-9]{40}", build["baseline"])
        and all(
            re.fullmatch("[a-f0-9]{64}", build["binaries"][n])
            for n in (
                "D3D12RenderBackend.dll",
                "GPUBackendTester.exe",
                "TestGraphSync.slang",
                "D3D12MArd.dll",
            )
        ),
        "incomplete build or case manifest",
    )
    runs = set()
    results = {}
    for case in CASES:
        records = {}
        for mode in MODES:
            name = case + "-" + mode
            folder = root / name
            print("checking", name, flush=True)
            records[mode] = check_run(folder, case, mode, legacy, exclusive, pre_retirement)
            run = records[mode][0]["run"]
            require(run not in runs, name + " reused run")
            runs.add(run)
            timeline, ledger = evaluate(case, mode, records[mode])
            if mode == "detail":
                results[case] = ledger
                detailed = timeline
            else:
                # Only compare the workload and queue behavior. Separate processes own separate IDs.
                for a, b in zip(detailed, timeline, strict=True):
                    require(
                        all(a[k] == b[k] for k in ("index", "kind", "submissions")),
                        name + " changed behavior",
                    )
            require(fingerprint(folder) == build["cases"][name], name + " raw capture changed")
        if case == "mixed":
            rejected = controls(records["detail"], records["verify"])
    mixed = results["mixed"]
    for case in CASES[:-1]:
        require(results[case]["shapes"][case] == mixed["shapes"][case], case + " cold demand mismatch")
    require(
        mixed["shapes"]["large"]["aliasBytes"] > mixed["shapes"]["small"]["aliasBytes"] > 0
        and not mixed["shapes"]["zero"]["aliasBytes"],
        "indistinguishable demands",
    )
    return {"version": 1, "results": results, "rejected": rejected}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    historical = parser.add_mutually_exclusive_group()
    historical.add_argument("--legacy-format", action="store_true", help="read historical pre-pool GM-08B records only")
    historical.add_argument("--exclusive-format", action="store_true", help="read post-pool, pre-GM-10C records only")
    historical.add_argument("--pre-retirement", action="store_true", help="read packed, pre-GM-10E captures only")
    args = parser.parse_args()
    if (args.legacy_format or args.exclusive_format or args.pre_retirement) and not args.offline:
        parser.error("historical formats require --offline")
    root = args.results
    if not args.offline:
        collect(root)
    report = summarize(root, args.legacy_format, args.exclusive_format, args.pre_retirement)
    dest = root / "retention.json"
    if args.offline and dest.exists():
        require(report == gm.read(dest), "inconsistent retention summary")
    elif not args.offline:
        gm.write(dest, report)
    print("verified", len(report["results"]), "trajectories;", len(report["rejected"]), "negative controls")
    print(
        "mixed physical allocations",
        report["results"]["mixed"]["physicalCreated"],
        "released",
        report["results"]["mixed"]["physicalReleased"],
    )


if __name__ == "__main__":
    main()
