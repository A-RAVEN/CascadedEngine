"""Verify GPUGraph persistent CPU view ownership against real heap inventory."""

import argparse
import re
from pathlib import Path
from collections import Counter
from secrets import token_hex
import gpu_sync as gs
from gpu_sync import require


def reference(round_no, records):
    h = 14695981039346656037
    for i in range(records):
        for j in range(20):
            h = ((h ^ (round_no * 1000000 + i * 32 + j)) * 1099511628211) % 2**64
    return h


def phases(case, run):
    def line(phase, tail=""):
        return f"[buffer-views] v=1 case={case} phase={phase} run={run}{tail}"

    def inventory(label):
        return line("inventory", f" label={label}")

    def read(r, g, n, direct):
        return line(
            "verified",
            f" round={r} graph={g} records={n} words={n * 20} sentinel={0xF0000000 + 2 * r + g - 2}"
            f" value_hash={reference(r, n)} direct={direct}",
        )

    def rotate(r, base):
        for i in range(1, 5):
            yield line("rotated", f" round={r} step={i} direct={base + i}")

    yield line("start")
    if case == "cycles":
        yield inventory("baseline")
        for r in range(1, 4):
            yield line("unused", f" round={r} expired=1")
            yield inventory(f"R{r}Unused")
            for i, name in enumerate(("First", "Bound"), 1):
                yield read(r, i, 1025, (r - 1) * 6 + i)
                yield inventory(f"R{r}{name}")
            yield from rotate(r, (r - 1) * 6 + 2)
            yield line("expired", f" round={r} inputs=1025 output=1")
            yield inventory(f"R{r}Retired")
    elif case == "failure":
        yield inventory("FailureBaseline")
        yield line("probe-complete")
        yield inventory("FailureRetired")
    else:
        yield read(1, 1, 1, 1)
        yield inventory("OldBound")
        yield from rotate(1, 1)
        yield inventory("OldRetired")
        yield line("old-released", " alive=1")
        yield read(2, 1, 1, 1)
        yield inventory("NewBound")
        yield line("old-expired", " expired=1")
        yield read(2, 2, 1, 2)
        yield inventory("NewRebound")
        yield from rotate(2, 2)
        yield line("expired", " round=2 inputs=1 output=1")
        yield inventory("NewRetired")
    yield line("pass")


def events(raw, case, run):
    active, published, used, page_owner = {}, {}, set(), {}
    stage = Counter()
    inv, stages, reuse = [], [], []
    repeated = 0
    seq = 0
    require(raw[0] == "run " + run, "run mismatch")
    pending = None
    for i, text in enumerate(raw[1:], 2):
        where = f"{case}/views.log:{i}"
        op, gen, *rest = text.split()
        require(re.fullmatch("[1-9][0-9]*", gen), where)
        if op == "inventory":
            pages, free, size = map(int, rest)
            require(
                pending is None
                and 0 <= free <= size == 1024 * pages
                and size - free == sum(k[0] == gen for k in active)
                and pages == sum(v == gen for v in page_owner.values()),
                where + " inventory",
            )
            inv.append((gen, pages, free, size))
            stages.append(stage)
            stage = Counter()
            reuse.append(repeated)
            repeated = 0
            continue
        if op == "probe":
            require(case == "failure" and not active and rest == ["ok"] and gen == inv[0][0], where)
            stage["probe", "", ""] += 1
            continue
        page, slot, ticket, kind, obj = rest
        require(
            re.fullmatch("[1-9][0-9]*", page)
            and str(int(slot)) == slot
            and 0 <= int(slot) < 1024
            and page_owner.setdefault(page, gen) == gen,
            where,
        )
        loc, value = (gen, page, slot), (ticket, kind, obj)
        if op == "acquire":
            seq += 1
            require(
                ticket == str(seq) and loc not in active and (kind, obj) not in published, where + " acquire"
            )
            active[loc] = value
            published[kind, obj] = loc
            repeated += int(loc in used)
            used.add(loc)
        else:
            require(active.get(loc) == value and published.get((kind, obj)) == loc, where + " stale view")
            if op == "free":
                del active[loc], published[kind, obj]
        if pending:
            require(op == "copy" and pending == (loc, value), where + " missing copy")
            pending = None
        elif op in ("acquire", "hit") and case != "failure":
            pending = loc, value
        else:
            require(op == "free" or (case == "failure" and op in ("acquire", "hit")), where)
        stage[op, kind, obj] += 1
    require(not stage and not pending, "unexpected tail")
    return inv, stages, reuse, active


def verify(case, run, lines, raw, baseline):
    expected = list(phases(case, run))
    if lines != expected:
        index = next(
            (i for i, (want, got) in enumerate(zip(expected, lines)) if want != got),
            min(len(expected), len(lines)),
        )
        want = expected[index] if index < len(expected) else "<end>"
        got = lines[index] if index < len(lines) else "<end>"
        raise ValueError(f"{case} run={run} event {index + 1}: expected {want}, got {got}")
    inv, stages, reuse, active = events(raw, case, run)
    gen = inv[0][0]
    require(len(inv) == sum("phase=inventory" in x for x in expected), case + " inventory count")
    if case == "cycles":
        require(inv[0] == (gen, 0, 0, 0) and not stages[0], "baseline")
        for r in range(1, 4):
            p = 4 * r - 3
            prefix = f"R{r}"
            first = Counter({("acquire", "SRV", prefix + "I" + str(i)): 1 for i in range(1025)})
            first["acquire", "UAV", prefix + "O"] = 1
            copies = Counter({("copy", k, o): 1 if k == "SRV" else 1025 for _, k, o in first})
            hits = Counter({("hit", k, o): n for (_, k, o), n in copies.items()})
            retired = Counter({("free", k, o): 1 for _, k, o in first})
            require(
                stages[p : p + 4]
                == [
                    Counter(),
                    first + copies + Counter({("hit", "UAV", prefix + "O"): 1024}),
                    hits + copies,
                    Counter() if baseline else retired,
                ],
                prefix + " bindings",
            )
            require(inv[p] == inv[p - 1] and inv[p + 1] == inv[p + 2], prefix + " unchanged")
            pages = r + 1 if baseline else 2
            bound = pages * 1024 - 1026 * (r if baseline else 1)
            require(
                inv[p + 1] == (gen, pages, bound, pages * 1024)
                and inv[p + 3] == (gen, pages, bound if baseline else pages * 1024, pages * 1024),
                prefix + " retired",
            )
            require(bool(reuse[p + 1]) == (not baseline and r > 1), prefix + " reuse")
            print(prefix, "retired", inv[p + 3], "reuse", reuse[p + 1])
        require(len(active) == (3078 if baseline else 0), "terminal imbalance")
    elif case == "failure":
        require(inv == [(gen, 0, 0, 0), (gen, 1, 1024, 1024)] and not active, "failure rollback")
        require(
            [(t[0], t[1], *t[5:]) for t in map(str.split, raw[2:-2])]
            == [
                (a, gen, k, "Probe")
                for a, k in (
                    ("acquire", "SRV"),
                    ("acquire", "UAV"),
                    ("free", "UAV"),
                    ("hit", "SRV"),
                    ("acquire", "UAV"),
                    ("acquire", "CBV"),
                    ("free", "SRV"),
                    ("free", "UAV"),
                    ("free", "CBV"),
                )
            ]
            and raw[-2] == f"probe {gen} ok",
            "failure sequence",
        )
    else:
        new = inv[2][0]

        def pair(op, name):
            return Counter({(op, "SRV", name + "I"): 1, (op, "UAV", name + "O"): 1})

        require(
            gen != new
            and not active
            and inv
            == [
                (gen, 1, 1022, 1024),
                (gen, 1, 1023, 1024),
                (new, 1, 1022, 1024),
                (new, 1, 1022, 1024),
                (new, 1, 1024, 1024),
            ],
            "rebuild inventory",
        )
        require(
            stages
            == [
                pair("acquire", "Old") + pair("copy", "Old"),
                Counter({("free", "UAV", "OldO"): 1}),
                pair("acquire", "New") + pair("copy", "New"),
                Counter({("free", "SRV", "OldI"): 1}) + pair("hit", "New") + pair("copy", "New"),
                pair("free", "New"),
            ],
            "rebuild stages",
        )


def controls(case, run, lines, raw, baseline):
    def reject(name, bad=raw, log=lines):
        try:
            verify(case, run, log, bad, baseline)
        except (ValueError, RuntimeError, IndexError) as exc:
            if log is not lines:
                require(
                    f"run={run}" in str(exc) and "phase=" in str(exc) and "round=" in str(exc),
                    f"{case} {name}: missing mismatch location",
                )
            print("rejected", case, name, str(exc))
            return
        raise ValueError("accepted " + name)

    def changed(i, offset, val):
        row = raw[i].split()
        row[offset] = val
        return raw[:i] + [" ".join(row)] + raw[i + 1 :]

    reject("truncated", raw[:-1])
    reject("wrong-run", ["run other"] + raw[1:])
    if case == "cycles":
        reject("missing copy", raw[:4] + raw[5:])
        reject("live collision", changed(5, 3, raw[3].split()[3]))
        reject("cross-generation", changed(4, 1, "99"))
        reject("wrong contents", log=[x.replace("value_hash=", "value_hash=9") for x in lines])
        reject("stale round", log=[x.replace("round=2", "round=1") for x in lines])
    if not baseline:
        i = next(i for i, x in enumerate(raw) if x.startswith("free "))
        reject("duplicate free", raw[:i] + raw[i : i + 1] + raw[i:])
        reject("wrong owner", changed(i, 1, "99"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--baseline", action="store_true")
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    root = args.results
    cases = ["cycles"] if args.baseline else ["cycles", "rebuild", "failure"]
    if not args.offline:
        gs.manifest(root)
        for case in cases:
            gs.run(
                root / case,
                "d3d12",
                "TestBufferViews",
                trace=False,
                extra=dict(CASCADED_VIEW_CASE=case, CASCADED_VIEW_RUN=token_hex(16)),
            )
    build = gs.read(root / "build.json")
    require(
        "CA_SHADER_LIFETIME_PROBES:BOOL=ON" in build["config"]
        and all(
            re.fullmatch("[a-f0-9]{64}", build["binaries"][k])
            for k in ["GPUBackendTester.exe", "D3D12RenderBackend.dll"]
        ),
        "probe build",
    )
    runs = set()
    for case in cases:
        folder = root / case
        config = gs.read(folder.with_suffix(".json"))
        run = config["env"]["CASCADED_VIEW_RUN"]
        print("checking", case, run, flush=True)
        require(
            config["version"] == 1
            and type(config["exit"]) is int
            and config["limit"] == gs.LIMIT
            and config["env"]["CASCADED_TEST_OFFSCREEN"] == "1"
            and re.fullmatch("[a-f0-9]{32}", run)
            and run not in runs
            and config["test"] == "TestBufferViews"
            and config["api"] == "d3d12"
            and config["env"]["CASCADED_VIEW_CASE"] == case
            and config["timeout"] == 180
            and config["env"]["CASCADED_GS_TRACE"] == "0"
            and config["args"][1:-1]
            == ["--backend", "d3d12", "--test", "TestBufferViews", "--headless", "1", "--report"],
            case + " configuration",
        )
        runs.add(run)
        log, _ = gs.inspect(folder, config)
        gs.reject(lambda: gs.inspect(folder, dict(config, exit=1)), "child failed")
        rows = gs.read(folder / "report.json")
        gs.reject(
            lambda: gs.regression.check_records([dict(rows[0], exit_code=1)], ["TestBufferViews"]),
            "unsuccessful",
        )
        print("rejected", case, "inner and outer exit contradictions")
        lines = [x for x in log.splitlines() if x.startswith("[buffer-views]")]
        raw = (folder / "views.log").read_text(encoding="ascii").splitlines()
        verify(case, run, lines, raw, args.baseline)
        controls(case, run, lines, raw, args.baseline)
        print(case, run, "verified")


if __name__ == "__main__":
    main()
