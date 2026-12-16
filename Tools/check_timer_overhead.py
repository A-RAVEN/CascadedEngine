"""Bounded P0 timer experiment. Replay uses only Python's standard library."""
import argparse
import copy
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import statistics
import subprocess
import sys
from functools import lru_cache

BIN = Path(__file__).resolve().parents[1] / "out/build/x64-relWithDebugInfo/bin"
FILES = ("TimerAudit.exe", "ThreadManager.dll")
BATCH = 1024
SEED = 1729
TIMEOUT = 15
MODES = {"direct": ["bare", "off", "default", "advance"], "pool": ["off", "default", "advance"]}


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def cases(pairs):
    for path in MODES:
        for mode in MODES[path]:
            if mode != "bare":
                yield 0, path, mode, "memory"
                if path == "direct":
                    yield 0, path, mode, "unique"
    for pair in range(1, pairs + 1):
        for path, modes in MODES.items():
            for mode in modes if pair % 2 else reversed(modes):
                yield pair, path, mode, "time"


def fingerprints():
    return {f: hashlib.sha256((BIN / f).read_bytes()).hexdigest() for f in FILES}


def capture(case):
    pair, path, mode, phase = case
    row = dict(pair=pair, path=path, mode=mode, phase=phase)
    try:
        p = subprocess.run([BIN / FILES[0], mode, path, phase], cwd=BIN,
                           capture_output=True, timeout=TIMEOUT)
        data = p.stdout
        row["status"] = "complete" if not p.returncode else f"exit {p.returncode}"
    except subprocess.TimeoutExpired as exc:
        data = exc.stdout or b""
        row["status"] = "timeout"
    # Ignore module logs, including their raw addresses and ANSI escapes.
    for line in data.decode(errors="replace").splitlines():
        if "P0 " not in line:
            continue
        kind, *fields = line.split("P0 ", 1)[1].split()
        try:
            values = {k: int(v) for k, v in (field.split("=") for field in fields)}
        except ValueError:
            row["status"] = "truncated"
            break
        row.setdefault(kind, []).append(values)
    return row


def collect(file, pairs):
    require(5 <= pairs <= 100, "expected 5..100 pairs")
    meta = dict(format=1, pairs=pairs, config="RelWithDebInfo", clock="steady_clock/ns",
                system=platform.platform(), cpu=platform.processor(), logical=os.cpu_count(),
                timeoutSeconds=TIMEOUT, sha256=fingerprints())
    file.parent.mkdir(exist_ok=True, parents=True)
    with file.open("w", encoding="utf-8", newline="\n") as out:
        print(json.dumps(meta), file=out)
        for case in cases(pairs):
            row = capture(case)
            print(json.dumps(row, separators=(",", ":")), file=out, flush=True)
            if row["status"] != "complete":
                break
        require(meta["sha256"] == fingerprints(), "binaries changed during capture")


def work(i):
    x = i + SEED
    for _ in range(8):
        x = ((x ^ (x >> 16)) * 0x45D9F3B) & 0xFFFFFFFF
    return x | 1


@lru_cache(None)
def checksum(batch):
    return sum(work(i) for i in range((batch - 1) * BATCH, batch * BATCH))


def trend(values):
    a, b, c = values
    if a < b < c and c >= 2 * a:
        return "growing"
    if max(values) - min(values) <= max(1, 0.02 * max(values)):
        return "stable"
    return "inconclusive"


def check_run(row):
    require(row["status"] == "complete", "incomplete: " + row["status"])
    pool = row["path"] == "pool"
    timed = row["phase"] == "time"
    enabled = row["mode"] in ("default", "advance")
    advance = row["mode"] == "advance"
    workers = 4 if pool else 0
    start, = row["start"]
    end, = row["exit"]
    require((start["service"], start["editor"], start["workers"], start["seed"], start["limitMiB"])
            == (int(enabled), 2, workers, SEED, 512), "configuration mismatch")
    require(end["destroyed"] == workers and end["bound"] == 0, "TLS exit or service unbind")
    require(len(row["work"]) == 32, "truncated workload")
    for i, sample in enumerate(row["work"], 1):
        require((sample["batch"], sample["count"], sample["sum"]) == (i, BATCH, checksum(i))
                and sample["ns"] > 0, f"work mismatch at batch {i}")
    if timed and not pool:
        cold, = row["cold"]
        require(cold["names"] == 2 * enabled and cold["value"] == work(0) and cold["ns"] >= 0,
                "unexpected first registration")
    checkpoints = [32] if timed else [8, 16, 32, 33]
    require([p["batch"] for p in row["point"]] == checkpoints, "missing checkpoint")
    require(all(0 < p["bytes"] <= 512 << 20 for p in [start, *row["point"], end]), "private bytes")
    require([(s["batch"], s["lane"]) for s in row["tls"]] ==
            [(b, lane) for b in checkpoints for lane in range(workers + 1)], "missing TLS sample")
    for p in row["point"]:
        b = min(32, p["batch"])
        names = 1 + b * BATCH if row["phase"] == "unique" else 2
        require(p["editor"] == 0 and (p["names"] > 0 if pool and enabled else p["names"] == names * enabled),
                "registration or editor mismatch")
    lanes = [row["tls"][lane::workers + 1] for lane in range(workers + 1)]
    if enabled:
        require(len({lane[0]["thread"] for lane in lanes}) == len(lanes), "aliased thread")
    for index, lane in enumerate(lanes):
        previous = 0
        for s in lane:
            b = min(32, s["batch"]) + (4 if timed else 0)
            require(s["capacity"] >= s["live"] >= 0 and s["published"] >= s["history"] >= 0,
                    "invalid retention counters")
            require(s["frame"] == s["submits"] == advance * b, "publication mismatch")
            received = s["live"] + s["published"]
            require(received >= previous and (s["submits"] or not s["published"]),
                    "inconsistent event count")
            previous = received
            if not enabled:
                require(s["thread"] == -1 and received == 0, "events while disabled")
            else:
                require(s["thread"] == lane[0]["thread"] >= 0 and received > 0, "missing receiver")
                if not pool:
                    require(received == 2 * (b * BATCH + int(timed)), "scope count mismatch")
                elif index:
                    require(received >= b * BATCH // workers, "missing worker events")
    if not timed:
        return dict(live=[trend([s["live"] for s in lane[:3]]) for lane in lanes],
                    peakLive=[max(s["live"] for s in lane) for lane in lanes],
                    peakCapacity=[max(s["capacity"] for s in lane) for lane in lanes],
                    names=trend([p["names"] for p in row["point"][:3]]),
                    privateBytes=[p["bytes"] for p in [start, *row["point"], end]])


def distribution(values):
    return dict(p50=statistics.median(values), p95=sorted(values)[math.ceil(len(values) * .95) - 1])


def stats(rows):
    batches = [[s["ns"] / BATCH for s in row["work"]] for row in rows]
    pooled = [x for run in batches for x in run]
    costs = [statistics.median(run) for run in batches]
    report = dict(batchNsPerTask=distribution(pooled), tasksPerSecond=distribution(
        [1e9 / statistics.mean(run) for run in batches]))
    if rows[0]["path"] == "direct":
        report.update(coldPairNs=distribution([r["cold"][0]["ns"] for r in rows]),
                      batchNsPerSlot=distribution([x / 2 for x in pooled]))
    return costs, report


def analyze(meta, runs):
    require(meta["format"] == 1 and 5 <= meta["pairs"] <= 100 and meta["config"] == "RelWithDebInfo"
            and meta["clock"] == "steady_clock/ns" and all(len(meta["sha256"][f]) == 64 for f in FILES),
            "invalid experiment or build identity")
    memory, timing = {}, {}
    expected = list(cases(meta["pairs"]))
    for i, case in enumerate(expected):
        label = "/".join(map(str, case))
        require(i < len(runs), f"missing {label}")
        row = runs[i]
        try:
            require(tuple(row[k] for k in ("pair", "path", "mode", "phase")) == case, "unpaired or reordered")
            result = check_run(row)
        except (KeyError, TypeError, ValueError) as exc:
            raise ValueError(f"{label}: {exc}") from exc
        if result:
            memory[label] = result
    require(len(runs) == len(expected), "unexpected extra samples")
    for path, modes in MODES.items():
        reports = timing[path] = {}
        costs = {}
        for mode in modes:
            rows = [r for r in runs if r["phase"] == "time" and r["path"] == path and r["mode"] == mode]
            costs[mode], reports[mode] = stats(rows)
        for mode, base in [("default", "off"), ("advance", "off"), ("advance", "default"), ("off", "bare")]:
            if base not in costs:
                continue
            delta = [a - b for a, b in zip(costs[mode], costs[base])]
            report = dict(nsPerTask=delta, medianNsPerTask=statistics.median(delta))
            if path == "direct":
                report["medianNsPerScope"] = statistics.median(delta) / 2
            reports[f"{mode}-{base}"] = report
    return dict(pairs=meta["pairs"], memory=memory, timing=timing)

def self_test(meta, runs):
    require(trend([100, 200, 400]) == "growing", "append-only control")
    fixture = copy.deepcopy(next(r for r in runs if r["path"] == "direct" and r["phase"] == "memory"
                                 and r["mode"] == "advance"))
    for s in fixture["tls"]:
        s["capacity"] = 65536
    require(check_run(fixture)["live"] == ["stable"], "capacity control")
    fixture["mode"] = "default"
    for s in fixture["tls"]:
        s["live"] += s["published"]
        s.update(frame=0, submits=0, published=0, history=0)
    require(check_run(fixture)["live"] == ["growing"], "append-only TLS control")
    print("PASS append-only / stable length with retained capacity")
    for what, key, value in [("count", "count", 1), ("checksum", "sum", 1),
                             ("timeout", "status", "timeout"), ("memory", "status", "memory_limit"),
                             ("receiver", "thread", -1), ("truncated", "work", [])]:
        damaged = runs.copy()
        index = max(i for i, r in enumerate(runs) if r["mode"] == "default")
        row = damaged[index] = copy.deepcopy(runs[index])
        target = row["work"][0] if key in ("count", "sum") else row["tls"][0] if key == "thread" else row
        target[key] = value
        try:
            analyze(meta, damaged)
        except ValueError as exc:
            print(f"PASS rejected {what}: {exc}")
        else:
            raise ValueError(f"accepted {what}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--capture", type=Path, help="write fresh JSONL samples")
    source.add_argument("--replay", type=Path, help="verify saved JSONL samples")
    parser.add_argument("--pairs", type=int, default=6)
    parser.add_argument("--summary", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    file = args.capture or args.replay
    require(not args.summary or args.summary.resolve() != file.resolve(), "summary would overwrite input")
    if args.capture:
        collect(file, args.pairs)
    with file.open(encoding="utf-8") as stream:
        meta = json.loads(stream.readline())
        rows = []
        order = cases(meta["pairs"])
        for number, line in enumerate(stream, 2):
            case = next(order, ("extra",))
            try:
                rows.append(json.loads(line))
            except json.JSONDecodeError as error:
                raise ValueError(f"{'/'.join(map(str, case))}: invalid JSONL line {number}") from error
    report = analyze(meta, rows)
    if args.self_test:
        self_test(meta, rows)
    data = json.dumps(report, indent=2) + "\n"
    if args.summary:
        args.summary.write_text(data, encoding="utf-8", newline="\n")
    else:
        print(data, end="")
    print(f"PASS {len(rows)} processes, {meta['pairs']} pairs", file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, TypeError, KeyError, IndexError) as error:
        sys.exit(f"FAIL {error}")
