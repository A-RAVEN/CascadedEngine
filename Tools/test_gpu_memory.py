"""Exercise GM-01, GM-02A and GM-06C verifiers against copies of real captures."""
from copy import deepcopy
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

import check_gpu_memory as gpu


def check(root, api):
    count = 0
    def case(test, n=0):
        raw = gpu.inputs(root / gpu.key(api, test, True, n))
        gpu.verify(*raw)
        return raw

    def reject(raw, label, mutate):
        nonlocal count
        clone = deepcopy(raw)
        mutate(*clone[:3])
        try:
            gpu.verify(*clone)
        except (ValueError, KeyError, StopIteration, TypeError):
            count += 1
            return
        raise AssertionError(f"{api} accepted {label}")

    stats = case(gpu.STATS)
    # Test the domain checks alone so an inventory mismatch cannot hide a gap.
    sample = deepcopy(stats[2][1])
    domain = next(d for d in sample["domains"] if d["allocated"])
    def domain_case(reason=None, **changes):
        nonlocal count
        before = domain.copy()
        domain.update(changes)
        try:
            gpu.validate_domains(sample)
            if reason is not None:
                raise AssertionError(f"accepted {changes}")
        except ValueError as exc:
            if not reason or reason not in str(exc):
                raise
            count += 1
        finally:
            domain.update(before)

    domain_case("blocks inconsistent", blocks=0)
    domain_case("allocations inconsistent", allocations=0)
    domain.update(blocks=1, capacity=8, allocated=0, allocations=0, freeBytes=8, ranges=2, largest=7)
    domain_case()
    domain_case(largest=3)
    domain_case("ranges cannot fit", ranges=3)
    domain_case("ranges cannot fit", ranges=gpu.MAX)
    domain_case("blocks inconsistent", blocks=9)
    domain_case("blocks inconsistent", capacity=0, freeBytes=0, ranges=0, largest=0)
    domain_case("allocations inconsistent", allocations=1)
    domain_case("allocations inconsistent", allocations=9, allocated=8, freeBytes=0, ranges=0, largest=0)

    for key, value in (("version", 2), ("generation", 0), ("run", "another"), ("status", "changed"),
                       ("sequence", 1), ("graphStagesDuringSample", 1), ("detailedScans", 0)):
        reject(stats, key, lambda c, r, s: s[1].update({key: value}))
    for key, value in (("objects", True), ("requested", -1), ("alignment", 0), ("allocated", 2**64),
                       ("bucket", "256"), ("allocations", 1)):
        reject(stats, key, lambda c, r, s: next(g for g in s[1]["groups"] if g["purpose"] == "buffer").update({key: value}))
    for key in ("domains", "groups", "budgets", "contexts"):
        reject(stats, "duplicate " + key, lambda c, r, s: s[1][key].append(s[1][key][0]))
    reject(stats, "missing events", lambda c, r, s: s[1].update(events=[]))
    reject(stats, "false release", lambda c, r, s: next(
        e for e in s[1]["events"] if e["purpose"] == "buffer").update(released=1000))
    reject(stats, "stale allocator", lambda c, r, s: s[3].update(domains=s[1]["domains"]))
    reject(stats, "missing phase", lambda c, r, s: s.pop())
    reject(stats, "missing field", lambda c, r, s: s[1]["domains"][0].pop("freeBytes"))
    reject(stats, "free bytes", lambda c, r, s: s[1]["domains"][0].update(freeBytes=2**63))
    reject(stats, "unexplained budget", lambda c, r, s: s[1]["budgets"][0].update(budget=None, reason=""))
    reject(stats, "outer exit", lambda c, r, s: c.update(exit=1))
    reject(stats, "missing exit", lambda c, r, s: c.pop("exit"))
    reject(stats, "inner exit", lambda c, r, s: r[0].update(exit_code=2))
    reject(stats, "forged graph inventory", lambda c, r, s: next(
        g for g in s[11]["groups"] if g["purpose"] == "graph" and g["allocated"]).update(allocations=8))
    valid = deepcopy(stats)
    valid[2][1]["budgets"][0].update(usage=0, budget=None, reason="query-unavailable")
    valid[2][2]["budgets"][0].update(usage=2**53+3, budget=gpu.MAX)
    gpu.verify(*valid)
    other = deepcopy(valid[2][1])
    other["instance"] += 1
    try:
        gpu.difference(valid[2][0], other, "objects")
    except ValueError:
        count += 1
    else:
        raise AssertionError("accepted different instance")
    upload = case(gpu.UPLOAD, 33)
    reject(upload, "still submitted", lambda c, r, s: next(
        x for x in s[3]["contexts"] if x["pages"]).update(state="submitted"))
    reject(upload, "stale cycle", lambda c, r, s: next(
        x for x in s[-5]["contexts"] if x["previous"]["sequence"])["previous"].update(payload=1))
    reject(upload, "temporary count", lambda c, r, s: next(
        x for x in s[1]["contexts"] if x["pages"])["current"].update(temporaryRequests=19))
    with TemporaryDirectory() as temp:
        path = Path(temp) / "bad.json"
        for data in ('{"broken":', '{"size":1,"size":2}'):
            path.write_text(data, encoding="utf8")
            try:
                gpu.read(path)
            except ValueError:
                count += 1
            else:
                raise AssertionError("invalid JSON")
        gpu.write(path, valid[2])
        if gpu.read(path)[2]["budgets"][0]["usage"] != 2**53+3:
            raise AssertionError('uint64 usage did not round trip')
    print(f"{api}: valid and unavailable budgets, uint64 round trip, {count} invalid inputs rejected")


def check_pool(root):
    import re
    import gpu_persistent_buffers as lifetime

    results = lifetime.suite(root, ("d3d12",), pool=True)
    detail = gpu.inputs(root / "d3d12-pooled-detail")
    timing = gpu.inputs(root / "d3d12-pooled-time", snapshots=False)
    witness = gpu.inputs(root / "d3d12-pooled-verify", snapshots=False)
    exclusive = gpu.inputs(root / "d3d12-separate-detail")
    rejected = []

    def reject(raw, label, mutate, reason):
        config, report, samples, log = deepcopy(raw)
        modified = mutate(config, report, samples, log)
        try:
            lifetime.verify(config, report, samples, log if modified is None else modified)
        except ValueError as exc:
            gpu.require(reason in str(exc), f"{label} rejected for an unexpected reason: {exc}")
            rejected.append(label)
            print(f"D3D12 pool rejected {label}: {exc}")
        else:
            raise AssertionError(f"D3D12 pool accepted {label}")

    def phase(samples, name):
        return next(s for s in samples if s["phase"] == "persistent." + name)

    def cold(samples):
        return phase(samples, "r0.held")

    def first_page(samples):
        return cold(samples)["persistentPages"][0]

    def rewrite(log, phase_name, field, value):
        changed, count = re.subn(rf"(\[persistent\][^\n]*?phase={re.escape(phase_name)} [^\n]*?\b{field}=)\d+",
                                 lambda match: match[1] + str(value), log)
        gpu.require(count == 1, f"missing or repeated control field {phase_name}/{field}")
        return changed

    reject(detail, "duplicate page identity", lambda c, r, s, log: cold(s)["persistentPages"].append(first_page(s)),
           "duplicate ('id',)")

    def repeat_charge(c, r, s, log):
        groups = cold(s)["groups"]
        page = next(g for g in groups if g["source"] == gpu.PAGE_SOURCE)
        groups.append(dict(page, reason="duplicate-charge"))

    reject(detail, "duplicate physical allocation", repeat_charge, "ledger count/bytes disagree with page inventory")
    reject(detail, "overlapping slices", lambda c, r, s, log: first_page(s)["slices"][1].update(
        offset=first_page(s)["slices"][0]["offset"]), "overlapping persistent slice ranges")
    reject(detail, "slice beyond last usable slot", lambda c, r, s, log: first_page(s)["slices"][0].update(
        offset=gpu.POOL_CAPACITY - gpu.POOL_CAPACITY % lifetime.RECORD_BYTES), "persistent slice bounds")
    reject(detail, "wrong page generation", lambda c, r, s, log: first_page(s).update(
        generation=cold(s)["bufferGeneration"] + 1), "persistent page device generation")
    reject(detail, "wrong usable bytes", lambda c, r, s, log: first_page(s).update(
        free=first_page(s)["free"] + lifetime.RECORD_BYTES), "persistent page capacity equation")

    def omit_pending(c, r, s, log):
        snapshot = phase(s, "r0.initial.submitted")
        page = snapshot["persistentPages"][0]
        entry = next(item for item in page["slices"] if item["pending"])
        entry["pending"] = False
        page["pending"] -= entry["bytes"]
        page["live"] += entry["bytes"]

    reject(detail, "omitted pending slice with balanced page totals", omit_pending,
           "persistent pending slices disagree with retained slots")

    def omit_slot_reference(c, r, s, log):
        omit_pending(c, r, s, log)
        snapshot = phase(s, "r0.initial.submitted")
        page = snapshot["persistentPages"][0]
        missing = next(item["id"] for item in page["slices"] if not item["pending"])
        for slot in snapshot["contexts"]:
            if missing in slot["retainedSlices"]:
                slot["retainedSlices"].remove(missing)

    reject(detail, "omitted pending and slot reference", omit_slot_reference, "slot retained slice count")

    def empty_page(c, r, s, log):
        page = first_page(s)
        page.update(slices=[], live=0, pending=0, free=page["capacity"] - page["tail"])

    reject(detail, "retained empty page", empty_page, "persistent empty page exceeds retention budget")

    def inflate_page_events(c, r, s, log):
        for snapshot in s[1:]:
            for event in snapshot["events"]:
                if event["source"] == gpu.PAGE_SOURCE:
                    event["allocated"] += gpu.POOL_CAPACITY

    reject(detail, "inflated accumulated allocation bytes", inflate_page_events, "allocated disagrees with sampled lifetimes")

    def misattribute_domain(c, r, s, log):
        domains = phase(s, "r0.initial.submitted")["domains"]
        main = next(d for d in domains if d["allocator"] == "main" and d["domain"] == "local")
        slot = next((d for d in domains if d["allocator"] != "main" and d["domain"] == "local" and d["allocated"]),
                    next(d for d in domains if d["allocator"] != "main" and d["domain"] == "local"))
        if slot["allocated"]:
            for field in ("allocated", "capacity"):
                main[field] += 1
                slot[field] -= 1
        else:
            # Discrete GPUs put slot uploads in non-local. Shift a physical
            # allocation into an unused local slot without changing segment totals.
            slot.update(blocks=max(1, slot["blocks"]), allocations=1, allocated=1, capacity=slot["capacity"] + 1)
            main["allocations"] -= 1
            for field in ("allocated", "capacity"):
                main[field] -= 1

    reject(detail, "physical bytes charged to a slot allocator", misattribute_domain,
           "persistent main/local allocated mismatch")
    reject(detail, "fake exclusive slices", lambda c, r, s, log: next(
        g for g in cold(s)["groups"] if g["source"] == gpu.SLICE_SOURCE).update(source="d3d12ma-resource"),
        "ledger count/bytes disagree with page inventory")
    reject(exclusive, "pooling in exclusive fixture", lambda c, r, s, log: rewrite(log, "r0.held", "pooled_created", 1000),
           "actual pooled/exclusive placement")
    reject(detail, "policy config mismatch", lambda c, r, s, log: c["environment"].update({gpu.POOL_ENV: "0"}),
           "persistent pool policy environment")
    reject(detail, "policy snapshot mismatch", lambda c, r, s, log: cold(s).update(bufferPooling=False),
           "persistent pool policy")
    reject(timing, "actual timing policy mismatch", lambda c, r, s, log: rewrite(log, "baseline", "pool_enabled", 0),
           "baseline actual pool policy")
    reject(timing, "wrong alignment setting", lambda c, r, s, log: rewrite(log, "baseline", "tight_alignment", 1),
           "tight alignment")
    reject(witness, "fake inactive verification", lambda c, r, s, log: rewrite(log, "r0.half.verified", "inactive_words", 0),
           "GPU inactive sentinel verification")
    reject(detail, "outer exit mismatch", lambda c, r, s, log: c.update(exit=17), "outer exit")
    reject(detail, "inner exit mismatch", lambda c, r, s, log: r[0].update(exit_code=17), "unsuccessful or malformed report")

    cases = {name: row for name, row in deepcopy(results).items() if name != "comparison"}
    cases["d3d12-pooled-detail"]["coldDomain"]["allocated"] = cases["d3d12-separate-detail"]["coldDomain"]["allocated"]
    try:
        lifetime.compare_pool(cases)
    except ValueError as exc:
        gpu.require("did not reduce actual main/local bytes" in str(exc), f"unexpected comparison error: {exc}")
        rejected.append("no physical savings")
        print(f"D3D12 pool rejected no physical savings: {exc}")
    else:
        raise AssertionError("D3D12 pool accepted unchanged physical allocation bytes")
    print(f"D3D12 pool: {len(rejected)} corruptions rejected for the expected reasons")


if __name__ == "__main__":
    for backend in gpu.APIS:
        check(Path(sys.argv[1]), backend)
        if len(sys.argv) > 2:
            import gpu_persistent_buffers
            gpu_persistent_buffers.controls(Path(sys.argv[2]), backend)
    if len(sys.argv) > 3:
        check_pool(Path(sys.argv[3]))
