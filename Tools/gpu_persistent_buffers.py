"""GM-02A. Interpret the persistent-buffer workload independently of the native fixture."""
from collections import defaultdict
import hashlib
import re
import secrets

import check_gpu_memory as gm
from check_gpu_memory import require, number, Sum, difference


TEST = "TestPersistentBuffers"
LAYOUTS = ("separate", "packed")
MODES = ("detail", "time", "verify")
RECORDS = range(1000)
WRITES = dict(initial=RECORDS, single=(417,), subset=range(3, 1000, 10), full=RECORDS, refill=range(0, 1000, 2))
TIMEOUT = 180
LIMIT = 32 << 20


def environment(api, layout, mode, run):
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_RUN=run,
               CASCADED_GPU_MEMORY_BACKEND=api, CASCADED_PERSISTENT_LAYOUT=layout, CASCADED_PERSISTENT_MODE=mode)
    if mode == "detail":
        env.update(CASCADED_GPU_MEMORY_STATS="1", CASCADED_GPU_MEMORY_REPORT="memory.json")
    return env


def arguments(api):
    return ["--backend", api, "--test", TEST, "--headless", "1", "--report", "report.json"]


def capture(exe, folder, api, layout, mode):
    run = secrets.token_hex(16)
    config = dict(schema=1, test=TEST, backend=api, layout=layout, mode=mode, run=run, enabled=mode == "detail",
                  timeoutSeconds=TIMEOUT, logLimit=LIMIT, command=[str(exe), *arguments(api)],
                  environment=environment(api, layout, mode, run), exit=None)
    gm.write(folder.with_suffix(".json"), config)
    try:
        with gm.child_config(config["environment"]):
            gm.regression.execute(config["command"], folder, TIMEOUT, LIMIT, quiet=True)
        config["exit"] = 0
        gm.regression.check_report(folder/"report.json", [TEST])
    except Exception as exc:
        config["error"] = str(exc)
        match = re.search(r"process exit (\d+)", str(exc))
        if match:
            config["exit"] = int(match[1])
        raise
    finally:
        if folder.is_dir():
            gm.write(folder/"config.json", config)


def checksum(values):
    h = 14695981039346656037
    for value in values:
        h = ((h ^ value) * 1099511628211) & gm.MAX
    return h


def reference():
    for rnd in range(3):
        versions = [0] * 1000
        for stage in ("initial", "static", "single", "subset", "full", "half", "refill"):
            if stage in WRITES:
                for index in WRITES[stage]:
                    versions[index] = list(WRITES).index(stage) + 1
            active = range(1, 1000, 2) if stage == "half" else RECORDS
            yield f"r{rnd}.{stage}", (len(active)*20, checksum(
                (rnd+1)*10000000 + versions[i]*100000 + i*32 + j for i in active for j in range(20)))


def parse(log):
    rows = {}
    for body in re.findall(r"\[persistent\] ([^\r\n\x1b]+)", log):
        record = gm.unique_fields(token.split("=", 1) for token in body.split())
        phase = record.pop("phase")
        require(phase not in rows, "repeated phase "+phase)
        rows[phase] = {k: v if k in ("mode", "layout") else number(int(v), k) for k, v in record.items()}
    return rows


def inventory(config, rows, samples):
    phases = ["persistent."+p for p in rows]
    snapshots = gm.check_samples(config, samples, phases=phases)
    base = samples[0]
    separate = config["layout"] == "separate"
    size, bucket = (80, "128") if separate else (80000, ">65536")
    source = "vma-allocation" if config["backend"] == "vulkan" else "d3d12ma-resource"
    where = dict(purpose="buffer", source=source)
    created = last_sequence = reused = 0
    slots, observations = {}, []
    history = {ctx["slot"]: (ctx["current"], ctx["previous"]) for ctx in base["contexts"]}
    require(all(not cycle["sequence"] for pair in history.values() for cycle in pair), "nonempty baseline")
    current = None
    for phase, row in rows.items():
        s = snapshots["persistent."+phase]
        if s is base:
            continue
        created += row.get("created", 0)
        counts = {field: difference(base, s, field, **where, bucket=bucket)
                  for field in ("objects", "allocated", "allocations", "requested", "dedicated")}
        def events(field):
            return Sum(s["events"], field, **where) - Sum(base["events"], field, **where)
        live = counts["objects"]
        require(live == counts["allocations"] == difference(base, s, "objects", purpose="buffer")
                and counts["requested"] == live*size and counts["allocated"] >= live*size, phase+" bucket")
        require(events("created") == created and events("requested") == created*size
                and events("released") == created-live, phase+" lifecycle events")
        require(live >= row["objects"], phase+" missing active targets")
        retained = live-row["objects"]
        if phase == "r0.held":
            require(not retained and counts["allocated"] == gm.domain_delta(base, s, "allocated")
                    and live == gm.domain_delta(base, s, "allocations"), phase+" cold allocation")
        if phase == "drained":
            require(live == 0, "unreleased targets after drain")
        if phase.endswith(".submitted"):
            stage = phase.split(".")[1]
            advanced = [c for c in s["contexts"] if c["current"]["sequence"] > last_sequence]
            require(len(advanced) == 1 and advanced[0]["current"]["sequence"] == last_sequence + 1,
                    phase+" unexpected upload sequence")
            slot = advanced[0]
            cycle = slot["current"]
            n = len(WRITES[stage])
            require(cycle["requests"] == n and cycle["payload"] == n*80
                    and slot["state"] in ("submitted", "completed"), phase+" physical upload cycle")
            require(slot["slot"] in history and slot["previous"] == history[slot["slot"]][0],
                    phase+" lost previous cycle")
            history[slot["slot"]] = (cycle, slot["previous"])
            if slot["slot"] in slots:
                reused += 1
            last_sequence = cycle["sequence"]
            slots[slot["slot"]] = cycle
            current = slot["slot"]
        require(history == {ctx["slot"]: (ctx["current"], ctx["previous"]) for ctx in s["contexts"]},
                phase+" unexpected upload cycle change")
        if current is not None:
            ctx = next(c for c in s["contexts"] if c["slot"] == current)
            if phase.endswith(".completed"):
                require(ctx["state"] == "completed", phase+" completion")
        groups = [g for g in s["groups"] if g["purpose"] == "buffer" and g["bucket"] == bucket]
        require(all(g["alignment"] and g["source"] == source for g in groups), phase+" allocation origin")
        observations.append(dict(phase=phase, active=row["active"], caller=row["objects"], retained=retained,
                                 created=created, released=created-live, slot=current, sequence=last_sequence,
                                 alignment=sorted({g["alignment"] for g in groups}),
                                 domains=sorted({g["domain"] for g in groups}), **counts))
    require(reused and all(c["state"] == "completed" for c in samples[-1]["contexts"] if c["slot"] in slots),
            "missing slot reuse or completion")
    return dict(identity=list(gm.identity(base)), source=source, bucket=bucket, reuse=reused, stages=observations)

def fingerprint(exe):
    binaries = [exe, *(exe.with_name(n) for n in ("VulkanRenderBackend.dll", "D3D12RenderBackend.dll",
                                                  "D3D12MArd.dll", "Scripting.Managed.dll")),
                gm.ROOT / "Test/Fixtures/GraphKernels/TestPersistentBuffers.slang"]
    return {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in binaries}


def capture_record(folder, config):
    # Bind diagnostics to the original run even if two backends produced identical pixels or hashes.
    names = ["config.json", "report.json", "stdout.log", "stderr.log", "test_output/"+TEST+".log"]
    if config["enabled"]:
        names.append("memory.json")
    return dict(run=config["run"], files={name: hashlib.sha256((folder/name).read_bytes()).hexdigest()
                                         for name in names})


def check_capture(folder, config, expected):
    require(capture_record(folder, config) == expected, folder.name+" capture changed")


def suite(root, apis, exe=None):
    path = root/"build.json"
    if exe:
        gm.write(path, fingerprint(exe))
    build = gm.read(path)
    require(len(build) == 6 and all(re.fullmatch("[0-9a-f]{64}", h) for h in build.values()), "missing fingerprint")
    index = root/"captures.json"
    manifest = {"build": build, "cases": {}} if exe else gm.read(index)
    require(manifest["build"] == build, "capture build changed")
    results, runs = {}, set()
    for api in apis:
        for layout in LAYOUTS:
            for mode in MODES:
                name = f"{api}-{layout}-{mode}"
                folder = root/name
                print(name, flush=True)
                if exe:
                    capture(exe, folder, api, layout, mode)
                raw = gm.inputs(folder, snapshots=mode == "detail")
                c = raw[0]
                require(c["run"] not in runs and c["backend"] == api and c["mode"] == mode and c["layout"] == layout,
                        name+" duplicate or mismatched case")
                require(not (folder/"memory.json").exists() or mode == "detail", "unexpected snapshots")
                runs.add(c["run"])
                if exe:
                    manifest["cases"][name] = capture_record(folder, c)
                    gm.write(index, manifest)
                else:
                    check_capture(folder, c, manifest["cases"][name])
                results[name] = verify(*raw)
    if exe:
        require(fingerprint(exe) == build, "build changed during run")
    else:
        summary = gm.read(root/"summary.json")
        for name, result in results.items():
            require(summary[name] == result, name+" changed summary")
    print(f"{len(results)} lifetime runs verified", flush=True)
    return results

def phases(verify):
    yield "baseline", 0
    for rnd in range(3):
        key = f"r{rnd}."
        yield key+"held", 1000
        for stage in ("initial", "static", "single", "subset", "full", "refill"):
            active = 1000
            release = {"full": ("half.released", 500), "refill": ("all.released", 0)}.get(stage)
            if stage == "refill":
                yield key+"refill.held", active
            if stage == "static":
                yield key+stage, active
            else:
                yield key+stage+".submitted", active
                if release and not verify:
                    yield key+release[0], release[1]
                    active = release[1]
                yield key+stage+".completed", active
            if verify:
                yield key+stage+".verified", active
                if release:
                    yield key+release[0], release[1]
                if stage == "full":
                    yield key+"half.verified", 500
    yield "drained", 0


def trace(config, log):
    rows = parse(log)
    mode, layout = config["mode"], config["layout"]
    packed = layout == "packed"
    expected = dict(phases(mode == "verify"))
    require(list(rows) == list(expected), "missing or out of order lifetime phase")
    checks = dict(reference()) if mode == "verify" else {}
    sentinel = 0xf0000000
    counters = defaultdict(list)
    owner = None
    direct = 0
    submissions = {}
    for phase, row in rows.items():
        active = expected[phase]
        require(row["v"] == 1 and row["layout"] == layout and row["mode"] == mode, phase+" header")
        if phase == "baseline":
            continue
        require(row["active"] == active and row["objects"] == (int(bool(active)) if packed else active),
                phase+" active objects")
        if phase.endswith(".held"):
            cold = "refill" not in phase
            count = (1 if packed else 1000) if cold else (0 if packed else 500)
            require(row["created"] == count and row["usage"] == 34 and row["stride"] == 80
                    and row["elements"] == (1000 if packed else 1), phase+" target descriptor")
            require(("create_ns" in row) == bool(count), phase+" creation timing")
            if count:
                counters["cold" if cold else "refill"].append([count, row["create_ns"]])
        if phase.endswith(".static"):
            require(row["requests"] == row["bytes"] == 0 and "upload_ns" not in row, "static upload")
        if phase.endswith((".submitted", ".completed", ".verified")):
            point = row["owner"], row["generation"]
            owner = owner or point
            require(all(owner) and owner == point and row["points"] == 1 and row["direct"]
                    and not row["copy"] and not row["compute"] and row["deferred"] == 1
                    and row["submissions"] and row["status"] == 3 and not row["error"] and not row["presents"],
                    phase+" submission identity")
            key, step = phase.rsplit(".", 1)
            if step == "completed":
                require(submissions[key] == (row["direct"], row["submissions"]), phase+" point mismatch")
            else:
                require(row["direct"] > direct, phase+" non-increasing point")
                direct = row["direct"]
            if step != "submitted":
                require(row["wait_status"] == 0 and "wait_ns" in row, phase+" missing completion")
            if step == "verified":
                sentinel += 1
                require(checks[key] == (row["words"], row["value_hash"]) and row["sentinel"] == sentinel
                        and "readback_ns" in row and "submit_ns" in row, phase+" GPU reference")
            elif step == "submitted":
                stage = key.split(".")[1]
                indices = WRITES[stage]
                require((row["requests"], row["bytes"], row["update_hash"]) ==
                        (len(indices), 80*len(indices), checksum(indices)), phase+" update set")
                submissions[key] = row["direct"], row["submissions"]
                counters[stage+".upload"].append([len(indices), row["upload_ns"]])
                counters[stage+".submit"].append([1, row["submit_ns"]])
            else:
                counters[key.split(".")[1]+".wait"].append([1, row["wait_ns"]])
    require("wait_ns" in rows["drained"], "missing final drain")
    return rows, dict(counters)


def verify(config, report, samples, log):
    api, layout, mode, run = (config[k] for k in ("backend", "layout", "mode", "run"))
    require(api in gm.APIS and layout in LAYOUTS and mode in MODES and re.fullmatch("[0-9a-f]{32}", run)
            and number(config["schema"], "schema") == 1 and config["test"] == TEST
            and config["enabled"] is (mode == "detail") and config["command"][1:] == arguments(api)
            and config["environment"] == environment(api, layout, mode, run)
            and config["timeoutSeconds"] == TIMEOUT and config["logLimit"] == LIMIT, "case configuration")
    require(number(config["exit"], "exit") == 0 and "error" not in config, "outer exit")
    gm.regression.check_records(report, [TEST])
    rows, times = trace(config, log)
    result = dict(run=run, layout=layout, mode=mode, backend=api, rounds=3, samples=len(samples),
                  durationMs=report[0]["duration_ms"], uploads=sum(r.get("requests", 0) for r in rows.values()))
    if mode == "detail":
        result.update(inventory(config, rows, samples))
    else:
        require(not samples, "snapshots in uninstrumented case")
        if mode == "verify":
            result["verifiedWords"] = sum(r.get("words", 0) for r in rows.values())
        else:
            result["cpuCountNs"] = times
    return result

def controls(root, api):
    """Exercise one fault per copy. Keep every original report and snapshot unchanged."""
    from copy import deepcopy
    from pathlib import Path
    import shutil
    from tempfile import TemporaryDirectory

    rejected = []
    for layout in LAYOUTS:
        folder = root/f"{api}-{layout}-detail"
        detail = gm.inputs(folder)
        verify(*detail)

        def reject(raw, label, change, reason):
            config, report, samples, log = deepcopy(raw)
            modified = change(config, report, samples, log)
            try:
                verify(config, report, samples, modified if modified is not None else log)
            except ValueError as exc:
                require(reason in str(exc), f"{label} rejected for an unexpected reason: {exc}")
                rejected.append(label)
            else:
                raise AssertionError(f"{api}/{layout} accepted {label}")

        reject(detail, "generation", lambda c, r, s, log: s[2].update(generation=s[2]["generation"]+1), "generation")
        reject(detail, "missing phase", lambda c, r, s, log: s.__delitem__(4), "phase index")
        reject(detail, "outer exit", lambda c, r, s, log: c.update(exit=17), "outer exit")
        reject(detail, "upload indices", lambda c, r, s, log: re.sub(
            "update_hash=[0-9]+", "update_hash=1", log, count=1), "update set")
        reject(detail, "active objects", lambda c, r, s, log: re.sub(
            r"(phase=r0.half.released active=500 objects=)\d+", r"\g<1>0", log, count=1), "active objects")
        reject(detail, "stride", lambda c, r, s, log: log.replace("stride=80", "stride=4", 1), "target descriptor")
        reject(detail, "changed point", lambda c, r, s, log: re.sub(
            r"(phase=r0.initial.completed [^\n]*?direct=)\d+", r"\g<1>9999", log, count=1), "point mismatch")

        def fake_upload(c, r, samples, log):
            item = next(s for s in samples if s["phase"] == "persistent.r0.initial.submitted")
            cycle = next(ctx["current"] for ctx in item["contexts"] if ctx["current"]["requests"])
            cycle["requests"] -= 1
        reject(detail, "slot requests", fake_upload, "physical upload cycle")

        def static_upload(c, r, samples, log):
            item = next(s for s in samples if s["phase"] == "persistent.r0.static")
            cycle = next(ctx["current"] for ctx in item["contexts"] if ctx["current"]["requests"])
            cycle["requests"] -= 1
        reject(detail, "static upload", static_upload, "unexpected upload cycle change")
        witness = gm.inputs(root/f"{api}-{layout}-verify", snapshots=False)
        verify(*witness)
        name = f"{api}-{layout}-verify"
        expected = gm.read(root/"captures.json")["cases"][name]
        check_capture(root/name, witness[0], expected)
        other = "vulkan" if api == "d3d12" else "d3d12"
        with TemporaryDirectory() as tmp:
            copy = Path(tmp)/name
            shutil.copytree(root/name, copy)
            logpath = "test_output/"+TEST+".log"
            shutil.copyfile(root/f"{other}-{layout}-verify"/logpath, copy/logpath)
            try:
                check_capture(copy, witness[0], expected)
            except ValueError as exc:
                require("capture changed" in str(exc), "unexpected log mismatch")
                rejected.append("swapped backend log")
            else:
                raise AssertionError(f"{name} accepted swapped backend log")
        reject(witness, "wrong contents", lambda c, r, s, log: re.sub(
            "value_hash=[0-9]+", "value_hash=0", log, count=1), "GPU reference")
        reject(witness, "missing verification", lambda c, r, s, log: re.sub(
            r"\[persistent\][^\n]+phase=r0.static.verified[^\n]+", "", log), "lifetime phase")
    print(f"{api}: {len(rejected)} persistent corruptions rejected")
