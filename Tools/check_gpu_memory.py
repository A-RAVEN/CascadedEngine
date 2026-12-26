"""Capture and verify one isolated GPU memory experiment per tester process."""
import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import secrets
import statistics
import sys
import time

import run_gpu_regression as regression

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "out/build/x64-relWithDebugInfo"
APIS = ("vulkan", "d3d12")
WRITES = (31, 32, 33, 64, 100, 1000)
STATS = "TestGPUMemoryStatistics"
UPLOAD = "TestGPUMemoryUploads"
EXTERNAL = "TestExternalTextureTransfer"
TRANSFER = "TestGraphTransfers"
DEFERRED = "TestDeferredGraphTransfers"
ORDINARY = "TestOrdinaryGraphRetirement"
PAIRED = (TRANSFER, DEFERRED, ORDINARY)
MAX = (1 << 64) - 1
POOL_ENV = "CASCADED_D3D12_BUFFER_POOL"
PAGE_SOURCE = "d3d12ma-structured-page"
SLICE_SOURCE = "d3d12-structured-slice"
LEGACY_POOL_STRIDE = 80  # Format 1 had fixed slots.
POOL_CAPACITY = 65536
PHASES = {
    STATS: [f"{group}.{stage}" for group in ("small", "large")
            for stage in ("baseline", "held", "summary", "released", "drained")]
    + [f"alias.{stage}" for stage in ("baseline", "submitted", "completed", "drained")]
    + [f"shared.{stage}" for stage in ("baseline", "held", "first-submitted", "second-submitted",
                                      "released", "completed", "drained")],
    EXTERNAL: ["external." + k for k in ("baseline", "before-copy", "first-copy-completed",
                                         "readback-completed", "released")],
    TRANSFER: ["transfers." + k for k in ("baseline", "submitted", "drained", "verified")],
    DEFERRED: ["deferred." + k for k in ("baseline", "first-upload-submitted", "first-draw-submitted",
                                         "released", "completed", "drained", "shared-verified")],
    ORDINARY: ["retirement." + k for k in ("baseline", "warmed", "submitted", "released", "drained", "verified")],
}


def require(value, message):
    if not value:
        raise ValueError(message)


def write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2, allow_nan=False) + "\n", encoding="utf8")


def unique_fields(pairs):
    result = {}
    for name, value in pairs:
        require(name not in result, f"duplicate JSON field {name}")
        result[name] = value
    return result


def read(path):
    try:
        return json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=unique_fields)
    except (OSError, ValueError) as exc:
        raise ValueError(f"{path}: {exc}") from exc


@contextmanager
def child_config(values):
    saved = {k: v for k, v in os.environ.items() if k.startswith(("CASCADED_", "TRACY_"))}
    try:
        for k in saved:
            os.environ.pop(k)
        os.environ.update(values)
        yield
    finally:
        for k in values:
            os.environ.pop(k, None)
        os.environ.update(saved)


def capture(exe, folder, api, test, enabled=True, writes=0):
    run = secrets.token_hex(16)
    command = [str(exe), "--backend", api, "--test", test, "--headless", "1", "--report", "report.json"]
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_RUN=run,
               CASCADED_GPU_MEMORY_BACKEND=api, CASCADED_GPU_MEMORY_REPORT="memory.json", **{POOL_ENV: "0"})
    if enabled:
        env["CASCADED_GPU_MEMORY_STATS"] = "1"
    if writes:
        env["CASCADED_GPU_MEMORY_WRITES"] = str(writes)
    config = dict(schema=2, poolFormat=2, command=command, environment=env, backend=api, test=test,
                  run=run, enabled=enabled, writes=writes, timeoutSeconds=180, logLimit=32 << 20)
    if test == UPLOAD and api == "vulkan":
        config["stagingFormat"] = 2
    print(f"{time.strftime('%H:%M:%S')} {folder}", flush=True)
    try:
        with child_config(env):
            regression.execute(command, folder, config["timeoutSeconds"], config["logLimit"], quiet=True)
        config["exit"] = 0
        regression.check_report(folder / "report.json", [test])
    except Exception as exc:
        config["error"] = str(exc)
        raise
    finally:
        if folder.is_dir():
            write(folder / "config.json", config)


def cases(suite):
    if suite in ("all", "resources"):
        yield STATS, True, 0
        yield EXTERNAL, True, 0
    if suite in ("all", "uploads"):
        for writes in WRITES:
            yield UPLOAD, True, writes
    if suite in ("all", "regression"):
        for test in PAIRED:
            yield test, False, 0
            yield test, True, 0


def number(n, key):
    require(type(n) is int and 0 <= n <= MAX, f"{key}: expected unsigned 64-bit integer")
    return n


def integers(row, fields):
    for k in fields.split():
        number(row[k], k)


def labels(row, *fields):
    for k in fields:
        require(isinstance(row[k], str) and row[k].strip(), f"missing {k}")


def unique(rows, *fields):
    require(isinstance(rows, list), f"invalid list of {fields}")
    seen = set()
    for row in rows:
        key = tuple(row[f] for f in fields)
        require(key not in seen, f"duplicate {fields}={key}")
        seen.add(key)
    return seen


def identity(s):
    return tuple(s[k] for k in ("run", "backend", "instance", "generation"))


def Sum(rows, field, **where):
    return number(sum(x[field] for x in rows if all(x[k] == v for k, v in where.items())), field)


def difference(a, b, field, **where):
    require(identity(a) == identity(b), "different run/backend/instance/generation")
    require(a["status"] == b["status"] == "ready" and a["mode"] == b["mode"] and
            a["gaps"] == b["gaps"] and a["sequence"] < b["sequence"], "incomparable snapshots")
    for key in ("domains", "budgets"):
        fields = ("allocator", "domain", "source") if key == "domains" else ("domain", "source")
        require(unique(a[key], *fields) == unique(b[key], *fields), f"different {key} coverage")
    return Sum(b["groups"], field, **where) - Sum(a["groups"], field, **where)


def validate_domains(s):
    domains = s["domains"]
    require(domains and s["budgets"], "missing domain or budget scope")
    unique(domains, "allocator", "domain")
    segments = unique(s["budgets"], "domain")
    allocators = {d["allocator"] for d in domains}
    require({(d["domain"],) for d in domains} == segments, "heap/segment coverage")
    if s["backend"] == "vulkan":
        require(allocators == {"vma"}, "VMA allocator coverage")
    else:
        require(allocators == {"main"} | {f"slot-{c['slot']}" for c in s["contexts"]} and
                segments == {("local",), ("non-local",)} and len(domains) == 2 * len(allocators),
                "D3D12MA allocator or segment coverage")
    for d in domains:
        labels(d, "allocator", "domain", "source")
        integers(d, "blocks capacity allocations allocated freeBytes")
        require(d["capacity"] == d["allocated"] + d["freeBytes"], f"{d['allocator']} capacity equation")
        for count, size in (("blocks", "capacity"), ("allocations", "allocated")):
            require(bool(d[count]) == bool(d[size]) and d[count] <= d[size],
                    f"{d['allocator']}/{d['domain']} {count} inconsistent with {size}")
        if s["mode"] == "detailed":
            integers(d, "ranges largest")
            require(d["largest"] <= d["freeBytes"] and bool(d["largest"]) == bool(d["ranges"]),
                    f"{d['allocator']} largest free range")
            require(not d["ranges"] or d["ranges"] - 1 <= d["freeBytes"] - d["largest"],
                    f"{d['allocator']}/{d['domain']} ranges cannot fit freeBytes")
        else:
            require(d["ranges"] is None and d["largest"] is None and d["rangeReason"] == "not-requested",
                    "summary contains ranges")
    for b in s["budgets"]:
        labels(b, "domain", "source")
        for key in ("usage", "budget"):
            if b[key] is None:
                labels(b, "reason")
            else:
                number(b[key], key)
    for field in ("capacity", "allocated", "allocations", "blocks", "freeBytes"):
        Sum(domains, field)


def verify_inventory(s):
    # Within this isolated suite every allocator-backed allocation has an owner.
    # Direct readbacks and imports must not be added to allocator statistics.
    domains = {d["domain"] for d in s["domains"]}
    rows = [g for g in s["groups"] if not g["direct"] and g["purpose"] != "external"]
    for g in rows:
        require(g["domain"] in domains, f"unknown allocation domain {g['domain']}")
    for domain in domains:
        for key in ("allocated", "allocations"):
            actual = Sum(s["domains"], key, domain=domain)
            registered = Sum(rows, key, domain=domain)
            require(actual == registered, f"{domain} {key}: allocator={actual}, inventory={registered}")


def verify_events(s, previous):
    fields = ("purpose", "source", "direct")
    current = {tuple(e[f] for f in fields): e for e in s["events"]}
    for k, old in previous.items():
        require(k in current, f"lost events {k}")
        for field in ("created", "released", "requested", "allocated", "unknownRequests", "unknownAllocations"):
            require(current[k][field] >= old[field], f"{k} cumulative {field} decreased")
    for g in s["groups"]:
        k = tuple(g[f] for f in fields)
        require(k in current, f"missing event source {k}")
    for k, event in current.items():
        live = event["created"] - event["released"]
        where = dict(zip(fields, k))
        for key in ("objects", "allocations"):
            require(Sum(s["groups"], key, **where) <= live, f"{k} {key} exceed live events")
        for key in ("requested", "allocated", "unknownRequests"):
            require(Sum(s["groups"], key, **where) <= event[key], f"{k} {key} exceeds cumulative events")
    return current


def validate_groups(s):
    unique(s["groups"], "purpose", "source", "domain", "bucket", "alignment", "direct", "reason")
    unique(s["events"], "purpose", "source", "direct")
    for g in s["groups"] + s["events"]:
        labels(g, "purpose", "source")
        require(g["purpose"] in ("buffer", "texture", "graph", "upload", "readback", "other", "external")
                and type(g["direct"]) is bool, "invalid purpose or ownership")
        integers(g, "requested allocated unknownRequests")
        if g["purpose"] == "external":
            require(not g["allocated"], "external memory counted as owned")
    for g in s["groups"]:
        labels(g, "domain", "bucket")
        integers(g, "objects allocations dedicated unattributed")
        require(g["unknownRequests"] <= g["objects"] and g["unattributed"] <= g["objects"]
                and g["dedicated"] <= g["allocations"], "group count")
        if g["alignment"] is not None:
            require(number(g["alignment"], "alignment") > 0, "zero alignment")
        if g["unknownRequests"] or g["unattributed"] or g["alignment"] is None:
            labels(g, "reason")
        if g["purpose"] == "buffer":
            require(g["bucket"] in ("128", "256", "1024", "4096", "65536", ">65536", "unknown"), "buffer bucket")
        else:
            require(g["bucket"] == "other", "non-buffer bucket")
    for e in s["events"]:
        integers(e, "created released unknownAllocations")
        require(max(e["released"], e["unknownRequests"], e["unknownAllocations"]) <= e["created"], "event count")
    for key in ("objects", "requested", "allocated", "allocations"):
        Sum(s["groups"], key)


def validate_contexts(s):
    unique(s["contexts"], "slot")
    sequences = set()
    for ctx in s["contexts"]:
        integers(ctx, "slot pages capacity temporaryBytes")
        require(ctx["slot"] and ctx["state"] in ("idle", "recording", "submitted", "completed", "unknown"),
                "invalid slot/state")
        retired = ctx.get("storageRetired", False)
        require(type(retired) is bool and
                (not retired or (ctx["state"] == "completed" and ctx["current"]["sequence"] and not ctx["temporaryBytes"])),
                "invalid retired slot")
        for kind in ("current", "previous"):
            cycle = ctx[kind]
            integers(cycle, "sequence requests payload occupied pagesUsed createdPages reusedPages "
                     "temporaryRequests temporaryRequested temporaryBytes aliasBindings aliasAllocations "
                     "aliasUnknown aliasRequested aliasVirtualBytes aliasBytes aliasReusedBindings aliasUnreferenced")
            seq = cycle["sequence"]
            if not seq:
                require(not any(cycle.values()), "unsequenced counters")
                continue
            require(seq not in sequences, f"duplicate cycle {seq}")
            sequences.add(seq)
            require(cycle["aliasUnreferenced"] + cycle["aliasReusedBindings"] <= cycle["aliasBindings"]
                    and cycle["pagesUsed"] == cycle["createdPages"] + cycle["reusedPages"] and
                    cycle["temporaryRequests"] <= cycle["requests"] and
                    cycle["aliasReusedBindings"] <= cycle["aliasBindings"] and
                    cycle["aliasUnreferenced"] <= cycle["aliasBindings"], f"cycle {seq} counts")
            if kind == "current":
                require(cycle["sequence"] > ctx["previous"]["sequence"], f"cycle {seq} order")
                if not retired:
                    require(cycle["occupied"] <= ctx["capacity"] and cycle["pagesUsed"] <= ctx["pages"],
                            f"cycle {seq} page capacity")


def pool_policy(config):
    return config.get("environment", {}).get(POOL_ENV)


def validate_persistent_pool(s, expected, *, required=False):
    fields = {"persistentPages", "bufferGeneration", "bufferPooling"}
    present = fields.intersection(s) or any("retainedSlices" in c for c in s["contexts"])
    if not required and not present:
        return
    require(fields.issubset(s), "missing persistent pool snapshot fields")
    generation = number(s["bufferGeneration"], "bufferGeneration")
    enabled = s["bufferPooling"]
    require(type(enabled) is bool and (expected is None or enabled is expected), "persistent pool policy")
    require(generation > 0 if s["backend"] == "d3d12" else not enabled and not generation,
            "persistent pool device generation")

    pages = s["persistentPages"]
    unique(pages, "id")
    require(enabled or not pages, "persistent pages with pooling disabled")
    pending, all_slices = set(), set()
    mixed = s.get("poolFormat") == 2
    capacity = POOL_CAPACITY
    buckets = {}
    for page in pages:
        integers(page, "id generation capacity allocated live pending free tail")
        require(page["id"] and page["generation"] == generation, "persistent page device generation or id")
        if mixed:
            integers(page, "unit largest frozen padding")
            unit = page["unit"]
            require("stride" not in page and unit % 2 == 1, "invalid virtual unit")
        else:
            unit = number(page["stride"], "legacy page stride")
            require(unit == LEGACY_POOL_STRIDE and "unit" not in page, "legacy page layout")
        tail = capacity % unit
        require(page["capacity"] == capacity and page["tail"] == tail
                and page["allocated"] >= capacity and type(page["sealed"]) is bool, "persistent page shape")
        slices = page["slices"]
        unique(slices, "id")
        require(slices, "persistent empty page exceeds retention budget")
        end = largest = padding = 0
        pending_bytes = live_bytes = 0
        for entry in sorted(slices, key=lambda row: number(row["offset"], "persistent slice offset")):
            integers(entry, "id bytes")
            offset, size = entry["offset"], entry["bytes"]
            require(entry["id"] and entry["id"] not in all_slices, "duplicate or zero persistent slice id")
            if mixed:
                integers(entry, "stride count reserved alignment")
                stride, count, reserved = entry["stride"], entry["count"], entry["reserved"]
                alignment = stride & -stride
                require(0 < stride <= 2048 and stride % 4 == 0 and count > 0 and size == stride * count and
                        stride == unit * alignment and entry["alignment"] == alignment and reserved == size and
                        2 * reserved <= capacity - tail, f"persistent slice {entry['id']} layout")
            else:
                reserved = stride = LEGACY_POOL_STRIDE
                require(size == reserved, "legacy persistent slice length")
            require(offset % stride == 0 and offset + reserved <= capacity - tail,
                    "persistent slice bounds or alignment")
            require(end <= offset, "overlapping persistent slice ranges")
            largest = max(largest, offset - end)
            padding += reserved - size
            end = offset + reserved
            bucket = next(str(v) for v in (128, 256, 1024, 4096, 65536) if size <= v)
            buckets.setdefault(bucket, []).append(size)
            all_slices.add(entry["id"])
            require(type(entry["pending"]) is bool, "persistent slice pending flag")
            if entry["pending"]:
                pending.add(entry["id"])
                pending_bytes += size
            else:
                live_bytes += size
        require(live_bytes == page["live"] and pending_bytes == page["pending"], "persistent page live/pending bytes")
        free = capacity - tail - pending_bytes - live_bytes - padding
        frozen = free if mixed and page["sealed"] else 0
        require(page["free"] == free - frozen, "persistent page capacity equation")
        if mixed:
            require(page["padding"] == padding and page["frozen"] == frozen and
                    page["largest"] == (0 if page["sealed"] else max(largest, capacity - tail - end)),
                    "persistent page padding, frozen or largest extent")

    retained = set()
    for ctx in s["contexts"]:
        ids = ctx.get("retainedSlices", []) if s["backend"] != "d3d12" else ctx["retainedSlices"]
        require(isinstance(ids, list), "persistent slot slice list")
        slot = {number(i, "persistent retained slice id") for i in ids}
        require(len(slot) == len(ids) and slot <= all_slices, "duplicate or unknown persistent slot slice")
        require(not slot or ctx["state"] != "idle", "idle slot retains persistent slices")
        retained.update(slot)
    require(pending == retained, "persistent pending slices disagree with retained slots")

    # Ledger totals distinguish the one physical allocation per page from its logical views.
    group = {source: [g for g in s["groups"] if g["source"] == source]
             for source in (PAGE_SOURCE, SLICE_SOURCE)}
    events = {source: [e for e in s["events"] if e["source"] == source]
              for source in (PAGE_SOURCE, SLICE_SOURCE)}
    page_bytes = Sum(pages, "allocated")
    requested_bytes = sum(sum(values) for values in buckets.values())
    for source, live, requested, allocated in ((PAGE_SOURCE, len(pages), 0, page_bytes),
                                               (SLICE_SOURCE, len(all_slices), requested_bytes, 0)):
        physical = source == PAGE_SOURCE
        records = group[source]
        require(all(g["domain"] == "local" and not g["unknownRequests"] and
                    (g["alignment"] and g["bucket"] == "128" if physical else g["reason"] == "shared-physical-page")
                    for g in records), f"{source} domain, bucket or attribution")
        expected_group = dict(objects=0 if physical else live, requested=requested,
                              allocations=live if physical else 0, allocated=allocated,
                              unattributed=0 if physical else live)
        require(all(Sum(records, key) == value for key, value in expected_group.items()),
                f"{source} ledger count/bytes disagree with page inventory")
        if not physical:
            require({g["bucket"] for g in records} == buckets.keys() and
                    all(Sum(records, "objects", bucket=k) == len(v) and Sum(records, "requested", bucket=k) == sum(v)
                        and Sum(records, "unattributed", bucket=k) == len(v) for k, v in buckets.items()),
                    "persistent slice bucket attribution")
        counters = events[source]
        require(all(row["purpose"] == "buffer" and not row["direct"] for row in records + counters),
                f"{source} purpose or ownership")
        require(enabled or not counters, f"{source} events with pooling disabled")
        require(len(counters) <= 1 and (not live or counters), f"{source} event coverage")
        for event in counters:
            created = event["created"]
            require(created - event["released"] == live and (event["requested"] == 0 if physical else
                    event["requested"] == created * LEGACY_POOL_STRIDE if not mixed else
                    requested + 4 * event["released"] <= event["requested"] <= requested + capacity // 2 * event["released"]) and
                    not event["unknownRequests"] and event["unknownAllocations"] == (0 if physical else created),
                    f"{source} lifecycle event counts")
            require(event["allocated"] >= max(page_bytes, created * capacity) if physical else not event["allocated"],
                    f"{source} allocated event bytes")


def check_samples(config, samples, *, phases=None):
    test = config["test"]
    require(isinstance(samples, list) and samples, "no samples")
    if phases is not None:
        expected = phases
    elif test == UPLOAD:
        n = (len(samples) - 2) // 4
        require(2 <= n <= 8 and config["writes"] in WRITES, "upload cycle count")
        expected = (["uploads.baseline"] + [f"uploads.{i}.{p}" for i in range(n)
                    for p in ("submitted", "released", "completed", "before-readback")] + ["uploads.drained"])
    else:
        expected = PHASES[test]
    actual = [s["phase"] for s in samples]
    if actual != expected:
        index = next((i for i, pair in enumerate(zip(actual, expected)) if pair[0] != pair[1]),
                     min(len(actual), len(expected)))
        raise ValueError(f"{config['backend']} instance={samples[0].get('instance')} phase index {index}: "
                         f"expected {expected[index:index+1]}, got {actual[index:index+1]}")
    events = {}
    previous = scans = 0
    policy = pool_policy(config)
    pool_required = config["backend"] == "d3d12" and config.get("schema") == 2
    for s in samples:
        try:
            require(number(s["version"], "version") == 1 and s["unit"] == "bytes", "version/unit")
            if "poolFormat" in config or "poolFormat" in s:
                require(config.get("poolFormat", 2) == s.get("poolFormat") == 2, "persistent pool format")
            integers(s, "instance generation sequence sampleNs graphStagesDuringSample detailedScans")
            require(not s["graphStagesDuringSample"], "sample triggered graph operation")
            mode = "summary" if s["phase"].endswith(".summary") or s["phase"] == "uploads.baseline" else "detailed"
            require(s["mode"] == mode, "mode")
            if not config["enabled"]:
                require(s["status"] == "disabled" and not s["detailedScans"] and not any(
                    s[k] for k in ("groups", "events", "contexts", "domains", "budgets")), "disabled collector has data")
                require(not s.get("persistentPages"), "disabled collector has persistent pages")
                continue
            require(s["status"] == "ready", f"{s['status']}: {s['reason']}")
            require(s["backend"] == config["backend"] and s["run"] == config["run"] and
                    s["instance"] and s["generation"] and identity(s) == identity(samples[0]), "instance/generation")
            require(s["sequence"] > previous, "sample sequence")
            previous = s["sequence"]
            scans += int(mode == "detailed")
            require(scans == s["detailedScans"], "detailed scan count")
            require(s["gaps"] == samples[0]["gaps"], "inconsistent coverage")
            require(isinstance(s["gaps"], list) and s["gaps"] and all(isinstance(x, str) and x for x in s["gaps"]),
                    "missing coverage limits")
            validate_domains(s)
            validate_groups(s)
            validate_contexts(s)
            validate_persistent_pool(s, policy == "1" if policy is not None else None, required=pool_required or "poolFormat" in s)
            if "bufferGeneration" in samples[0] or "bufferGeneration" in s:
                require(s["bufferGeneration"] == samples[0]["bufferGeneration"], "changed buffer generation")
            verify_inventory(s)
            events = verify_events(s, events)
        except (ValueError, KeyError, TypeError) as exc:
            raise ValueError(f"{config['backend']} instance={s.get('instance')} phase={s['phase']}: {exc}") from exc
    return {s["phase"]: s for s in samples}


def domain_delta(a, b, field, **where):
    return Sum(b["domains"], field, **where) - Sum(a["domains"], field, **where)


def persistent(p):
    measured = {}
    for name, count, bucket in (("small", 1000, "128"), ("large", 1, ">65536")):
        base, held, summary, released, drained = (p[f"{name}.{stage}"] for stage in
                                                   ("baseline", "held", "summary", "released", "drained"))
        for key, delta in (("requested", 80000), ("objects", count), ("allocations", count)):
            require(difference(base, held, key, purpose="buffer", bucket=bucket) == delta ==
                    difference(base, held, key, purpose="buffer"), f"{name}.held {key} or bucket")
        sizes = {g["alignment"] for g in held["groups"] if g["purpose"] == "buffer" and g["bucket"] == bucket}
        require(sizes and None not in sizes, f"{name}.held unmeasured alignment")
        size = difference(base, held, "allocated", purpose="buffer", bucket=bucket)
        require(size >= 80000 and size == domain_delta(base, held, "allocated") and
                count == domain_delta(base, held, "allocations"), f"{name}.held allocator delta")
        for d in held["domains"]:
            domain = d["domain"]
            for key in ("allocated", "allocations"):
                require(domain_delta(base, held, key, domain=domain) ==
                        difference(base, held, key, purpose="buffer", domain=domain), f"{name}.held {domain} {key}")
        for key in ("objects", "requested", "allocations", "allocated"):
            require(Sum(summary["groups"], key) == Sum(held["groups"], key), f"{name}.summary {key}")
            for s in (released, drained):
                require(difference(base, s, key, purpose="buffer") == 0, f"{s['phase']} {key}")
        measured[name] = dict(count=count, requested=80000, allocated=size, alignment=sorted(sizes),
                              blockDelta=domain_delta(base, held, "capacity"),
                              drainedBlockDelta=domain_delta(base, drained, "capacity"))
    return measured


def resources(p, *, historical=False):
    result = persistent(p)
    a, b = p["alias.baseline"], p["alias.submitted"]
    cycles = [c["current"] for c in b["contexts"] if c["current"]["aliasBindings"]]
    require(len(cycles) == 1, "alias.submitted cycle")
    c = cycles[0]
    require(0 < c["aliasAllocations"] < c["aliasBindings"] - c["aliasUnreferenced"] == 5 and
            c["aliasBytes"] > 0 and c["aliasRequested"] == 60 and c["aliasUnknown"] == 4,
            "alias.submitted logical/physical inputs")
    for field, expected in (("objects", 5), ("allocations", c["aliasAllocations"]), ("allocated", c["aliasBytes"]),
                            ("requested", 60), ("unknownRequests", 4)):
        require(difference(a, b, field, purpose="graph") == expected, f"alias.submitted {field}")
    for key in ("allocated", "allocations"):
        require(domain_delta(a, b, key) == difference(a, b, key, purpose="graph") +
                difference(a, b, key, purpose="upload"), f"alias.submitted allocator {key}")
    require(c["aliasReusedBindings"] <= 5 and c["aliasVirtualBytes"] > c["aliasBytes"], "alias ranges")
    if b["backend"] == "vulkan":
        if not historical:
            require((c["aliasBindings"], c["aliasUnreferenced"]) == (5, 0),
                    "alias.submitted Vulkan duplicate native bindings")
        require(c["aliasReusedBindings"] and c["aliasUnreferenced"] ==
                Sum(b["events"], "created", source="vulkan-unreferenced-alias-binding"), "alias overlap/placeholder")
    require(any(x["current"] == c and x["state"] == "completed" for x in p["alias.completed"]["contexts"]),
            "alias.completed completion state")
    result["alias"] = {k: v for k, v in c.items() if k.startswith("alias")}
    for phase in ("held", "first-submitted", "second-submitted", "released", "completed", "drained"):
        s = p[f"shared.{phase}"]
        for key in ("objects", "allocations"):
            require(difference(p["shared.baseline"], s, key, purpose="texture") == int(phase != "drained"),
                    f"{s['phase']} texture {key}")
    return result


def external(p):
    def change(purpose, field, **where):
        def total(stage):
            return Sum(p["external." + stage]["events"], field, purpose=purpose, **where)
        return total("first-copy-completed") - total("before-copy")

    for purpose, direct in (("external", False), ("readback", True)):
        for field in ("created", "released"):
            require(change(purpose, field, direct=direct) == 1, f"external.first-copy {purpose} {field}")
    size = change("readback", "allocated", direct=True)
    require(change("external", "allocated") == 0 and change("readback", "requested", direct=True) == 164
            and size >= 164, "external.first-copy allocated/requested")
    return dict(borrowed=1, directRequest=164, directAllocation=size)


def fields(line):
    return {k: number(int(v), k) for k, v in re.findall(r"\b(\w+)=(\d+)\b", line)}


def graph_log(log, phase):
    lines = [s for s in log.splitlines() if f"[gpu-memory-graph] phase={phase} " in s]
    require(len(lines) == 1, f"{phase} graph observation")
    row = fields(lines[0])
    for key in ("dispatch queueWait batchWait contextWait slotWait drainWait idleWait idle deferredSubmit "
                "record allocatorReset aliasBoundary").split():
        integers(row, f"{key} {key}Ns")
    return row


def uploads(p, n, log, policy, *, legacy_staging=False):
    vk = p["uploads.baseline"]["backend"] == "vulkan"
    if vk and legacy_staging:
        pages, capacity, occupied, temporary = 1, 64 << 20, (n - 1) * 256 + 80, 0
    elif vk:
        # Replay the fixed 80-byte requests of GM-01 independently. A subsequent
        # request can use an earlier page's remaining tail.
        sizes, tails = [], []
        for _ in range(n):
            i = next((i for i in range(len(sizes)) if sizes[i]-tails[i] >= 80), len(sizes))
            if i == len(sizes):
                sizes.append(min(1 << 20, sizes[-1]*2) if sizes else 1 << 16)
                tails.append(0)
            tails[i] += 80
        pages, capacity, occupied, temporary = len(sizes), sum(sizes), sum(tails), 0
    elif policy == "whole":
        # Only selected explicitly to recheck historical GM-01 samples.
        pages = min(n, 32)
        capacity = occupied = pages * 65536
        temporary = n - pages
    else:
        require(policy == "packed", "unknown D3D12 upload policy")
        per_page = 65536 // 80
        pages = (n + per_page - 1) // per_page
        capacity, occupied, temporary = pages * 65536, n * 80, 0
    require(not any(x["pages"] for x in p["uploads.baseline"]["contexts"]), "expected cold pages")
    observations = [fields(s) for s in log.splitlines() if "[gpu-memory] uploads cycle=" in s]
    require(len(observations) == (len(p) - 2) // 4, "upload readback count")
    seen, records = {}, []
    sequence = 0
    for i, obs in enumerate(observations):
        phase = f"uploads.{i}.submitted"
        slot = obs["slot"]
        require(obs["cycle"] == i and obs["writes"] == n and obs["verifiedBytes"] == 80*n and
                obs["completionWait"] == 1 and obs["sequence"] > sequence, f"{phase} byte verification/sequence")
        sequence = obs["sequence"]
        graph = graph_log(log, phase)
        require(graph["deferredSubmit"] == 1 and graph["dispatch"] == 1 and not graph["idle"], f"{phase} submit")
        ctx = next((x for x in p[phase]["contexts"] if x["slot"] == slot), None)
        require(ctx and ctx["state"] in ("submitted", "completed"), f"{phase} slot {slot}")
        c = ctx["current"]
        expected = dict(sequence=sequence, requests=n, payload=n*80, pagesUsed=pages, occupied=occupied,
                        temporaryRequests=temporary, temporaryRequested=80*temporary,
                        reusedPages=pages if slot in seen else 0, createdPages=0 if slot in seen else pages)
        for key, value in expected.items():
            require(c[key] == value, f"{phase} {key}={c[key]}, expected {value}")
        require(ctx["pages"] == pages and ctx["capacity"] == capacity and
                ctx["temporaryBytes"] == c["temporaryBytes"] and
                c["temporaryBytes"] >= c["temporaryRequested"] and bool(c["temporaryBytes"]) == bool(temporary),
                f"{phase} capacity or temporary bytes")
        if vk and not legacy_staging:
            live = len(seen.keys() | {slot})
            records_here = [g for g in p[phase]["groups"] if g["purpose"] == "upload" and g["allocations"]]
            require(all(g["source"] == "vma-upload-page" and not g["direct"] for g in records_here)
                    and Sum(records_here, "requested") == live*capacity
                    and Sum(records_here, "allocated") >= live*capacity, f"{phase} VMA upload bytes")
            require(Sum(p[phase]["events"], "created", purpose="upload") == live*pages and
                    not Sum(p[phase]["events"], "released", purpose="upload"), f"{phase} unexpected page churn")
        if slot in seen:
            require(ctx["previous"] == seen[slot], f"{phase} previous cycle")
        seen[slot] = c
        for stage in ("released", "completed", "before-readback"):
            row = next(x for x in p[f"uploads.{i}.{stage}"]["contexts"] if x["slot"] == slot)
            if stage != "released":
                require(row["state"] == "completed", f"uploads.{i}.{stage} completion state {row['state']}")
            require(row["current"] == c and row["pages"] == pages, f"uploads.{i}.{stage} early reset")
        if not vk:
            for key, value in (("allocated", capacity+c["temporaryBytes"]), ("allocations", pages+temporary)):
                require(Sum(p[phase]["domains"], key, allocator=f"slot-{slot}") == value, f"{phase} allocator {key}")
        require(Sum(p[phase]["groups"], "allocations", purpose="upload") == len(seen)*(pages+temporary),
                f"{phase} live upload inventory")
        records.append(dict(slot=slot, sequence=sequence, created=c["createdPages"], reused=c["reusedPages"],
                            temporaryBytes=c["temporaryBytes"], waitNs=obs["completionWaitNs"], graph=graph))
    require(records[0]["slot"] == records[-1]["slot"], "cold slot never reused")
    for ctx in p["uploads.drained"]["contexts"]:
        if ctx["slot"] in seen:
            require(ctx["state"] == "completed" and ctx["current"] == seen[ctx["slot"]] and ctx["pages"] == pages,
                    "uploads.drained missing completed cycle/cache")
    return dict(writes=n, payload=n*80, pages=pages, capacity=capacity, occupied=occupied,
                temporary=temporary, cycles=records)


def regression_evidence(test, log):
    if test == TRANSFER:
        submit, drain = (graph_log(log, f"transfers.{p}") for p in ("submitted", "drained"))
        require(submit["dispatch"] == submit["deferredSubmit"] == drain["idle"] == 1 and
                not submit["idle"] and not drain["dispatch"], "transfer submit/drain")
        return dict(submit=submit, drain=drain)
    if test == DEFERRED:
        match = re.search(r"\[graph-fence\] query=\d+ deferredGraphs=24/24 pendingQueries=(\d+)", log)
        require(match and int(match[1]) <= 24, "missing deferred graph evidence")
        ops = [fields(line) for line in log.splitlines() if re.search(r"\[graph-fence\] (initialize|patch) shared buffer", line)]
        require(len(ops) == 2 and all(not o["error"] and o["submitted"] == o["count"] == o["deferred"] == 1
                                      for o in ops), "shared buffer submission")
        return dict(submitted=24, pending=int(match[1]), shared=ops)
    ops = [(m[1], fields(m[0])) for m in re.finditer(r"\[ordinary\] (upload|sample) [^\n]+", log)]
    require([(k, o["index"]) for k, o in ops] == [(k, i) for i in range(12) for k in ("upload", "sample")]
            and all(o["deferredSubmit"] == 1 and o["context"] for _, o in ops) and
            "all 12 snapshots and retired texture references verified" in log, "ordinary retirement evidence")
    return dict(submitted=len(ops), **{k: sum(o[k] for _, o in ops) for k in ("contextWait", "batchWait")})


def check_config(c, report):
    api, test, enabled, n = (c[k] for k in ("backend", "test", "enabled", "writes"))
    require(number(c["schema"], "schema") in (1, 2) and api in APIS and type(enabled) is bool and
            (test, enabled, number(n, "writes")) in cases("all"), "invalid case")
    require(number(c["exit"], "exit") == 0 and "error" not in c, "outer process failed")
    require(c["command"][1:] == ["--backend", api, "--test", test, "--headless", "1", "--report", "report.json"],
            "command mismatch")
    env = c["environment"]
    require(re.fullmatch("[0-9a-f]{32}", c["run"]) and env["CASCADED_GPU_MEMORY_RUN"] == c["run"]
            and env["CASCADED_GPU_MEMORY_BACKEND"] == api and env["CASCADED_GPU_MEMORY_REPORT"] == "memory.json"
            and env.get("CASCADED_GPU_MEMORY_STATS") == ("1" if enabled else None)
            and env.get("CASCADED_GPU_MEMORY_WRITES") == (str(n) if n else None), "environment mismatch")
    require(pool_policy(c) == ("0" if c["schema"] == 2 else None), "exclusive persistent pool policy environment")
    regression.check_records(report, [test])


def verify(c, report, samples, log, policy="packed", *, historical=False, legacy_staging=False):
    try:
        return verify_run(c, report, samples, log, policy, historical, legacy_staging)
    except (ValueError, KeyError, TypeError, IndexError, StopIteration) as exc:
        instance = samples[0].get("instance") if isinstance(samples, list) and samples and isinstance(samples[0], dict) else "?"
        raise ValueError(f"run={c.get('run')} instance={instance}: {exc}") from exc


def verify_run(c, report, samples, log, policy, historical, legacy_staging):
    check_config(c, report)
    test = c["test"]
    p = check_samples(c, samples)
    if test == STATS:
        require(log.count("alias outputs=4 all pixels verified") == 1, "missing alias pixel verification")
        data = resources(p, historical=historical)
    elif test == EXTERNAL:
        data = external(p)
    elif test == UPLOAD:
        if c["backend"] == "vulkan":
            require(c.get("stagingFormat") == (None if legacy_staging else 2) and
                    log.count("[gpu-memory] vulkanStagingFormat=2") == int(not legacy_staging),
                    "Vulkan staging capture version")
        data = uploads(p, c["writes"], log, policy, legacy_staging=legacy_staging)
    else:
        data = regression_evidence(test, log)
        if c["backend"] == "d3d12" and test == TRANSFER and policy == "packed":
            witness = re.search(r"\[upload-ranges\] PASS verifiedBytes=(\d+) pageBytes=65536 pageLimit=32 stats=(\w+)", log)
            require(witness and witness[2] == ("checked" if c["enabled"] else "disabled"),
                    "missing D3D12 boundary, overflow or mixed readback")
            data["rangeBytes"] = int(witness[1])
    return dict(backend=c["backend"], test=test, run=c["run"], enabled=c["enabled"],
                instance=samples[0]["instance"], generation=samples[0]["generation"], samples=len(samples),
                durationMs=report[0]["duration_ms"], sampleNs=Sum(samples, "sampleNs"),
                medianSampleNs=statistics.median_low([s["sampleNs"] for s in samples]), data=data)


def inputs(folder, *, snapshots=True):
    cfg = read(folder / "config.json")
    def text(path):
        return path.read_text(encoding="utf8", errors="replace")
    log = text(folder / "test_output" / (cfg["test"] + ".log"))
    for path in folder.rglob("*.log"):
        match = re.search(r"VUID-|Validation Error|D3D12 (?:ERROR|CORRUPTION)|DEVICE_REMOVED|DEVICE_HUNG",
                          text(path), re.I)
        require(not match, f"validation diagnostic in {path}")
    return cfg, read(folder / "report.json"), read(folder / "memory.json") if snapshots else [], log


def key(api, test, enabled, n):
    return f"{api}-{test}-" + (str(n) if n else "on" if enabled else "off")


def suite(root, apis, suite_name, exe=None, policy="packed", *, historical=False, legacy_staging=False):
    result = {}
    runs = set()
    for api in apis:
        for test, enabled, n in cases(suite_name):
            name = key(api, test, enabled, n)
            folder = root / name
            if exe:
                capture(exe, folder, api, test, enabled, n)
            try:
                raw = inputs(folder)
                cfg = raw[0]
                require(key(cfg["backend"], cfg["test"], cfg["enabled"], cfg["writes"]) == name, "case mismatch")
                require(cfg["run"] not in runs, "reused run identifier")
                runs.add(cfg["run"])
                row = result[name] = verify(*raw, policy=policy, historical=historical, legacy_staging=legacy_staging)
                data = row["data"]
                if "rangeBytes" in data and enabled:
                    require(data["rangeBytes"] == result[key(api, test, False, n)]["data"]["rangeBytes"],
                            "readback coverage differs with statistics enabled")
                if test == UPLOAD:
                    desc = f"{data['pages']} pages, {data['temporary']} temporary"
                elif test == STATS:
                    desc = f"small/large {data['small']['allocated']}/{data['large']['allocated']} B"
                else:
                    desc = f"{row['samples']} samples, median {row['medianSampleNs']} ns"
                print(f"{name} OK {desc}", flush=True)
            except (ValueError, TypeError, KeyError, IndexError, StopIteration, OSError) as exc:
                raise ValueError(f"{folder}: {exc}") from exc
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    collect = sub.add_parser("collect")
    collect.add_argument("--results", required=True, type=Path, help="new output directory")
    collect.add_argument("--build-dir", type=Path, default=BUILD)
    summary = sub.add_parser("summary")
    summary.add_argument("results", type=Path)
    summary.add_argument("--historical", action="store_true", help="allow pre-GM-02B Vulkan placeholders")
    for cmd in (collect, summary):
        cmd.add_argument("--backend", choices=("both", *APIS), default="both")
        cmd.add_argument("--suite", choices=("all", "resources", "uploads", "regression", "persistent", "persistent-pool"),
                         default="all", help="Use persistent for GM-02A or persistent-pool for its D3D12 pool comparison")
    diff = sub.add_parser("diff")
    diff.add_argument("folder", type=Path, help="one tester process directory")
    diff.add_argument("before")
    diff.add_argument("after")
    for cmd in (summary, diff):
        cmd.add_argument("--legacy-vulkan-staging", action="store_true",
                         help="Vulkan uploads captured with 64 MiB staging pages before GM-04")
        cmd.add_argument("--policy", choices=("packed", "whole"), default="packed",
                         help="D3D12 buffer uploads: whole only for pre-MAT-07D captures")
    args = parser.parse_args()
    if args.action == "diff":
        raw = inputs(args.folder)
        if raw[0]["test"] == "TestPersistentBuffers":
            import gpu_persistent_buffers as persistent_test
            folder = args.folder.resolve()
            index = read(folder.parent/"captures.json")
            persistent_test.check_capture(folder, raw[0], index["cases"][folder.name])
            persistent_test.verify(*raw)
        else:
            verify(*raw, policy=args.policy, legacy_staging=args.legacy_vulkan_staging)
        p = {s["phase"]: s for s in raw[2]}
        a, b = p[args.before], p[args.after]
        difference(a, b, "objects")
        changes = {purpose: {field: difference(a, b, field, purpose=purpose)
                            for field in ("objects", "requested", "unknownRequests", "allocations", "allocated")}
                   for purpose in sorted({g["purpose"] for g in a["groups"] + b["groups"]})}
        output = dict(identity=identity(a), groups=changes,
                      domains={k: domain_delta(a, b, k) for k in ("capacity", "allocated", "freeBytes")})
        if raw[0]["test"] == "TestPersistentBuffers":
            output["byDomain"] = []
            for domain in b["domains"]:
                key = dict(allocator=domain["allocator"], domain=domain["domain"])
                delta = {k: domain_delta(a, b, k, **key) for k in
                         ("blocks", "capacity", "allocations", "allocated", "freeBytes", "ranges", "largest")}
                if any(delta.values()):
                    output["byDomain"].append(dict(**key, delta=delta))
        print(json.dumps(output))
        return
    apis = APIS if args.backend == "both" else (args.backend,)
    if args.suite == "persistent-pool":
        require(args.backend != "vulkan", "persistent-pool requires D3D12")
        apis = ("d3d12",)
    root = args.results.resolve()
    exe = None
    if args.action == "collect":
        exe = (args.build_dir / "bin/GPUBackendTester.exe").resolve(strict=True)
        root.mkdir(parents=True)
    if args.suite in ("persistent", "persistent-pool"):
        import gpu_persistent_buffers
        result = gpu_persistent_buffers.suite(root, apis, exe, pool=args.suite == "persistent-pool")
    else:
        result = suite(root, apis, args.suite, exe, getattr(args, "policy", "packed"),
                       historical=getattr(args, "historical", False),
                       legacy_staging=getattr(args, "legacy_vulkan_staging", False))
    if exe:
        write(root / "summary.json", result)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, TypeError, IndexError, StopIteration, RuntimeError) as exc:
        sys.exit(f"GPU memory check failed: {exc}")
