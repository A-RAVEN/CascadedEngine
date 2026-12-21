"""Exercise the verifier against copies of a real check_gpu_memory capture."""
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
        assert gpu.read(path)[2]["budgets"][0]["usage"] == 2**53+3
    print(f"{api}: valid and unavailable budgets, uint64 round trip, {count} invalid inputs rejected")


if __name__ == "__main__":
    for backend in gpu.APIS:
        check(Path(sys.argv[1]), backend)
