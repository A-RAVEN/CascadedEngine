"""Independently extract editor timings, or replay the sanitized interval records.

From the engine root, run this file without flags to check committed data.
--collect SESSION_ROOT expects vk1, dx, vk2 folders with capture.tracy and
their sibling <name>.spikes.json CLI outputs, all using warmup=60.
"""
import argparse
from bisect import bisect_left
from collections import Counter
import gzip
import hashlib
import json
from pathlib import Path
import statistics
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
NAMES = ("vk1", "dx", "vk2")
MS = 1_000_000


def check(ok, message):
    if not ok:
        raise ValueError(message)


def stats(times):
    intervals = [(b-a)/MS for a, b in zip(times, times[1:])]
    quantiles = statistics.quantiles(intervals, n=100, method="inclusive")
    return dict(n=len(intervals), mean=statistics.mean(intervals), p50=statistics.median(intervals),
                p95=quantiles[94], p99=quantiles[98], max=max(intervals),
                **{"over"+str(k): sum(t > k for t in intervals) for k in (16.67, 50, 100)})


def extract(root, case, exporter):
    folder = root/case
    cli = json.loads((root/(case+".spikes.json")).read_bytes())
    meta = json.loads((folder/"manifest.json").read_bytes())
    trace = folder/"capture.tracy"
    sha = hashlib.sha256(trace.read_bytes()).hexdigest()
    check(meta["sha256"] == sha == cli["sha256"] and meta["healthy"] and meta["observedSeconds"] >= 30,
          "stale or short capture")
    check(meta["exportTool"] == hashlib.sha256(exporter.read_bytes()).hexdigest(), "wrong exporter")
    check(cli["status"] == "ok" and cli["frameErrors"] == 0 and cli["warmup"] == 60, "bad report")
    # Use a different separator and parser. Partition RunFrame by the union
    # of every proper descendant, independent of the CLI's nesting stack.
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)/"cpu.tsv"
        with path.open("wb") as f:
            subprocess.run([exporter, "-u", "-s", "\t", trace], stdout=f, timeout=120, check=True)
        def rows():
            with path.open(encoding="utf8") as f:
                next(f)
                for line in f:
                    name, _, _, t, dt, tid, _ = line.split("\t")
                    yield name, int(t), int(t)+int(dt), int(tid)
        counts = Counter()
        runs, stamps, owners = [], [], set()
        for name, t, end, tid in rows():
            counts[name] += 1
            if name == "Editor.RunFrame":
                runs.append((t, end))
                owners.add(tid)
            if name == "present":
                stamps.append(t)
        reported = Counter()
        for z in cli["zones"]:
            reported[z["name"]] += z["n"]
        check(counts == reported and len(owners) == 1, "zone counts or thread identity")
        runs.sort()
        stamps.sort()
        check(len(runs) == len(stamps) == meta["frames"] and
              all(a <= t < b for (a, b), t in zip(runs, stamps)), "frame mapping")
        starts = [a for a, _ in runs]
        # Independently find the shortest enclosing zone between each pair
        # of boundaries in a long interval, without the CLI nesting stack.
        windows = [(a, b, []) for a, b in zip(stamps, stamps[1:]) if b-a > 16_670_000]
        window_ends = [b for a, b, pieces in windows]
        children = [[] for _ in runs]
        for name, t, end, tid in rows():
            if tid not in owners:
                continue
            j = bisect_left(window_ends, t+1)
            while j < len(windows) and windows[j][0] < end:
                a, b, pieces = windows[j]
                if t < end:
                    pieces.append((max(a, t), min(b, end), end-t, name))
                j += 1
            if name == "Editor.RunFrame":
                continue
            i = bisect_left(starts, t+1)-1
            if i >= 0 and end <= runs[i][1]:
                children[i].append((t, end))
        self_ns = []
        for (a, b), parts in zip(runs, children):
            covered, last = 0, a
            for t, end in sorted(parts):
                covered += max(0, end-max(t, last))
                last = max(last, end)
            self_ns.append(b-a-covered)
    declared, = [z for z in cli["zones"] if z["name"] == "Editor.RunFrame"]
    check(round(declared["self"]*MS) == sum(self_ns), "RunFrame self time")
    for label, values in [("all", stamps), ("afterWarmup", stamps[60:])]:
        for k, expected in stats(values).items():
            check(abs(cli["intervals"][label][k]-expected) < 1e-8, f"{label}/{k}")
    long = sorted([(i+1, b-a) for i, (a, b) in enumerate(zip(stamps, stamps[1:])) if b-a > 16_670_000],
                  key=lambda row: -row[1])
    check(long == [(s["frame"], round(s["duration"]*MS)) for s in cli["spikes"]], "long frame order")
    breakdown = []
    for s, (a, b, pieces) in zip(cli["spikes"], sorted(windows, key=lambda w: w[0]-w[1])):
        check((a, b) == (s["startNs"], s["endNs"]), "wrong spike timestamps")
        cuts = sorted({a, b} | {t for x, y, _, _ in pieces for t in (x, y)})
        costs, reported = Counter(), Counter()
        for x, y in zip(cuts, cuts[1:]):
            durations = [(dt, name) for lo, hi, dt, name in pieces if lo <= x and hi >= y]
            costs[min(durations)[1] if durations else "uncovered"] += y-x
        for z in s["contributions"]:
            reported[z["name"]] += round(z["ms"]*MS)
        reported["uncovered"] += round(s["uncovered"]*MS)
        check(costs == reported, "incorrect per-zone spike attribution")
        breakdown.append(dict(frame=s["frame"], durationNs=b-a, costsNs=dict(costs)))
        total = sum(z["ms"] for z in s["contributions"]) + s["ambiguous"] + s["uncovered"]
        check(abs(total-s["duration"]) < 1e-7, "inconsistent attribution")
        check(abs(s["previousTail"]+s["betweenFrames"]+s["nextHead"]-total) < 1e-7, "overlapping frames")
    # No absolute paths, raw logs, executable contents, process IDs or machine names.
    return dict(sha256=sha, backend=meta["backend"], modules=meta["modules"], observedSeconds=meta["observedSeconds"],
                evidence={k: meta[k] for k in ("healthy", "readable", "hostExit", "captureExit", "window", "workload",
                          "configuration", "duration", "diagnostics", "captureTool", "exportTool")}, spikes=breakdown,
                frames=meta["frames"], zones=sum(counts.values()), runFrameSelfNs=sum(self_ns),
                all=stats(stamps), afterWarmup=stats(stamps[60:])), stamps, self_ns


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--collect", type=Path)
    parser.add_argument("--exporter", type=Path, default=Path("tmp/tracy/bin/tracy-csvexport.exe"))
    args = parser.parse_args()
    path = HERE/"samples.csv.gz"
    results = HERE/"summary.json"
    if args.collect:
        records, output = {}, ["case,presentNsSinceFirst,runFrameSelfNs"]
        for case in NAMES:
            records[case], stamps, selfs = extract(args.collect, case, args.exporter)
            output.extend(f"{case},{t-stamps[0]},{v}" for t, v in zip(stamps, selfs))
            print("Verified original", case, flush=True)
        packed = gzip.compress(("\n".join(output)+"\n").encode(), mtime=0)
        path.write_bytes(packed)
        results.write_text(json.dumps(dict(samplesSHA256=hashlib.sha256(packed).hexdigest(), sessions=records),
                                      indent=2, sort_keys=True)+"\n", encoding="utf8")
    data = json.loads(results.read_bytes())
    check(hashlib.sha256(path.read_bytes()).hexdigest() == data["samplesSHA256"], "sample digest")
    series = {k: [] for k in NAMES}
    with gzip.open(path, "rt") as stream:
        check(next(stream).strip() == "case,presentNsSinceFirst,runFrameSelfNs", "columns")
        for line in stream:
            case, t, duration = line.split(",")
            series[case].append((int(t), int(duration)))
    for case, rows in series.items():
        row = data["sessions"][case]
        stamps, selfs = zip(*rows)
        check(len(rows) == row["frames"] and sum(selfs) == row["runFrameSelfNs"], "frame count or self time")
        check(stamps[0] == 0 and min(selfs) >= 0 and all(b > a for a, b in zip(stamps, stamps[1:])), "invalid samples")
        spikes = [(i+1, b-a) for i, (a, b) in enumerate(zip(stamps, stamps[1:])) if b-a > 16_670_000]
        check(sorted(spikes, key=lambda s: -s[1]) == [(s["frame"], s["durationNs"]) for s in row["spikes"]],
              "spike order")
        check(all(sum(s["costsNs"].values()) == s["durationNs"] for s in row["spikes"]), "spike totals")
        for key, values in [("all", stamps), ("afterWarmup", stamps[60:])]:
            for k, v in stats(values).items():
                check(abs(v-row[key][k]) < 1e-8, f"{case}/{key}/{k}")
        print("PASS", case, row["afterWarmup"])


if __name__ == "__main__":
    main()
