"""Pure CPU timeline analysis. All boundaries are half-open, in integer ns."""
from bisect import bisect_right
from collections import Counter, defaultdict
from decimal import Decimal

from .events import load

MS = 1_000_000
LIMITS = (16.67, 50, 100)


def distribution(values):
    values = sorted(values)
    n = len(values)

    def percentile(p):
        lo, part = divmod((n - 1) * p, 100)
        return (values[lo] * (100 - part) + values[min(lo + 1, n - 1)] * part) / (100 * MS)

    total = sum(values) / MS
    return dict(n=n, total=total, mean=total/n if n else None,
                p50=percentile(50) if n else None, p95=percentile(95) if n else None,
                p99=percentile(99) if n else None, max=values[-1]/MS if n else None)


def interval_stats(values):
    result = distribution(values)
    for limit in LIMITS:
        count = sum(v > round(limit*MS) for v in values)
        result[f"over{limit}"] = count
        result[f"perMinute{limit}"] = 60000 * count / result["total"] if result["total"] else None
    return result


def frames(sources, threads):
    ids = {i for i, (name, _, _) in enumerate(sources) if name == "Editor.RunFrame"}
    present = {i for i, (name, _, _) in enumerate(sources) if name == "present"}
    runs, points = [], []
    for tid, events in threads.items():
        for a, neg, k in events:
            if k in ids:
                runs.append((a, -neg, tid))
            elif k in present:
                points.append((a, -neg, tid))
    runs.sort()
    points.sort()
    errors = []
    pairs = []
    if not runs or len({r[2] for r in runs}) != 1:
        return runs, pairs, ["No unique Editor.RunFrame thread"]
    cursor = 0
    previous = None
    for i, (start, end, owner) in enumerate(runs):
        if cursor < len(points) and points[cursor][0] < start:
            errors.append(f"Unmatched Present before RunFrame #{i+1}")
            previous = None
            while cursor < len(points) and points[cursor][0] < start:
                cursor += 1
        first = cursor
        while cursor < len(points) and points[cursor][0] < end:
            cursor += 1
        if (cursor != first + 1 or not start <= points[first][0] <= points[first][1] <= end
                or (i and runs[i-1][1] > start) or (i+1 < len(runs) and end > runs[i+1][0])):
            errors.append(f"RunFrame #{i+1}: missing, ambiguous or overlapping Present")
            previous = None
            continue
        stamp = points[first][0]
        if previous is not None:
            # Frame and Present ordinals diverge if a frame was skipped.
            pairs.append((i, previous, stamp, first, points[first-1][2], points[first][2]))
        previous = stamp
    if cursor < len(points):
        errors.append("Unmatched trailing Present")
    return runs, pairs, errors


def add_slice(spikes, ends, tid, owner, key, start, end):
    """Intersect each disjoint self-time slice with affected Present intervals."""
    i = bisect_right(ends, start)
    while i < len(spikes) and spikes[i]["startNs"] < end:
        item = spikes[i]
        overlap = min(end, ends[i]) - max(start, item["startNs"])
        if tid == owner:
            item["selfNs"][key] += overlap
        else:
            item["otherNs"][tid] += overlap
        i += 1


def summarize_thread(tid, events, sources, spikes, ends, owner, warnings):
    durations = defaultdict(list)
    self_ns = Counter()
    unknown = set()
    stack = []
    cursor = 0

    def charge(t):
        if stack and t > cursor:
            key = stack[-1][2]
            self_ns[key] += t - cursor
            if spikes and cursor < ends[-1] and t > spikes[0]["startNs"]:
                add_slice(spikes, ends, tid, owner, None if stack[-1][3] else key, cursor, t)

    for start, neg_end, key in events:
        end = -neg_end
        durations[key].append(end-start)
        while stack and stack[-1][1] <= start:
            charge(stack[-1][1])
            cursor = stack.pop()[1]
        charge(start)
        cursor = start
        if end == start:
            continue
        ambiguous = bool(stack and (end > stack[-1][1] or (start, end) == stack[-1][:2]))
        if ambiguous:
            unknown.add(key)
            unknown.update(row[2] for row in stack)
            # Crossing zones cannot be nested. Keep the union covered, but
            # never attribute ambiguous self time to a specific source.
            while stack and stack[-1][1] < end:
                stack.pop()
        stack.append((start, end, key, ambiguous))
    while stack:
        charge(stack[-1][1])
        cursor = stack.pop()[1]
    if unknown:
        warnings.append(f"Thread {tid}: ambiguous self time for {len(unknown)} sources")
    if tid == owner:
        for item in spikes:
            item["ambiguousNs"] = item["selfNs"].pop(None, 0)
    for k, values in durations.items():
        name, file, line = sources[k]
        yield dict(thread=tid, name=name, file=file, line=line, self=None if k in unknown else self_ns[k]/MS,
                   **distribution(values))


def summarize(sources, threads, warmup=60, threshold=None):
    runs, pairs, errors = frames(sources, threads)
    warnings = errors[:10]
    owner = runs[0][2] if runs else None
    spikes = []
    if threshold is not None:
        for i, a, b, ordinal, tid, next_tid in pairs:
            if (b-a)/MS > threshold:
                spikes.append(dict(frame=i, nextFrame=i+1, thread=owner, startNs=a, endNs=b, duration=(b-a)/MS,
                                   present=ordinal, presentThread=tid, nextPresentThread=next_tid,
                                   phase="warmup" if ordinal <= warmup else "afterWarmup",
                                   previousTail=(runs[i-1][1]-a)/MS, nextHead=(b-runs[i][0])/MS,
                                   betweenFrames=(runs[i][0]-runs[i-1][1])/MS, selfNs=Counter(), otherNs=Counter()))
    ends = [s["endNs"] for s in spikes]
    zones = []
    for tid, events in threads.items():
        zones.extend(summarize_thread(tid, events, sources, spikes, ends, owner, warnings))
    if not pairs or pairs[-1][3] <= warmup:
        warnings.append("No usable intervals after warmup")
    intervals = dict(all=interval_stats([b-a for _, a, b, *_ in pairs]),
                     afterWarmup=interval_stats([b-a for _, a, b, ordinal, *_ in pairs if ordinal > warmup]))
    durations = [b-a for a, b, _ in runs]
    result = dict(warmup=warmup, gpu="not measured", warnings=warnings, frameErrors=len(errors),
                  runFrame=dict(distribution(durations), first=durations[0]/MS if runs else None,
                                last=durations[-1]/MS if runs else None), intervals=intervals, zones=zones)
    if threshold is not None:
        for item in spikes:
            costs, other, unknown = item.pop("selfNs"), item.pop("otherNs"), item.pop("ambiguousNs")
            item["contributions"] = [dict(name=sources[k][0], file=sources[k][1], line=sources[k][2], ms=v/MS)
                                     for k, v in costs.most_common()]
            item["otherThreadOverlap"] = [dict(thread=t, ms=v/MS) for t, v in other.most_common()]
            item["ambiguous"] = unknown/MS
            item["uncovered"] = (item["endNs"] - item["startNs"] - sum(costs.values()) - unknown)/MS
        result.update(threshold=threshold, spikes=sorted(spikes, key=lambda s: -s["duration"]))
    return result


def healthy(meta):
    return (isinstance(meta, dict) and meta.get("healthy") is True and meta.get("readable") is True
            and not meta.get("error") and all(type(meta.get(k)) is int and meta[k] == 0
                                              for k in ("hostExit", "captureExit")))


def analyze(path, tools, warmup, threshold=None):
    identity, sources, threads = load(path, tools)
    report = summarize(sources, threads, warmup, threshold)
    if identity["manifest"] is None:
        report["warnings"].append("No manifest: recording conditions unknown")
    elif not healthy(identity["manifest"]):
        report["warnings"].append("Unhealthy recording: see manifest diagnostics")
    return dict(identity, **report)


def delta(a, b):
    diff = b-a if a is not None and b is not None else None
    return dict(before=a, after=b, delta=diff, pct=100*diff/a if diff is not None and a else None)


def zone_totals(zones):
    # Tracy's numeric thread IDs are local to one recording.
    totals = defaultdict(lambda: Counter(n=0, total=0, self=0))
    for z in zones:
        group = totals[z["name"], z["file"], z["line"]]
        group["n"] += z["n"]
        group["total"] += z["total"]
        group["self"] = None if None in (group["self"], z["self"]) else group["self"] + z["self"]
    return totals


CONDITIONS = ("backend", "machine", "platform", "adapter", "configuration", "workload",
              "window", "diagnostics", "duration", "captureTool", "exportTool")


def compare(before, after, budget):
    reasons = []
    a, b = before.get("manifest") or {}, after.get("manifest") or {}
    for field in CONDITIONS:
        if a.get(field) in (None, "", "unknown") or a.get(field) != b.get(field):
            reasons.append(f"Unknown or different condition: {field}")
    if before["exporter"] != after["exporter"] or before["warmup"] != after["warmup"]:
        reasons.append("Different analysis parameters")
    for label, row in (("before", before), ("after", after)):
        if not healthy(row["manifest"]):
            reasons.append(f"{label}: missing manifest or unhealthy recording")
        if row["frameErrors"] or row["intervals"]["afterWarmup"]["n"] < 100:
            reasons.append(f"{label}: gaps or fewer than 100 post-warmup intervals")
    changes = {phase: {k: delta(v, after["intervals"][phase][k]) for k, v in stats.items()}
               for phase, stats in before["intervals"].items()}
    p95 = changes["afterWarmup"]["p95"]
    if not p95["before"]:
        reasons.append("Baseline P95 is zero or missing")
    left, right = zone_totals(before["zones"]), zone_totals(after["zones"])
    zones = []
    for key in sorted(left.keys() | right.keys()):
        kind = "added" if key not in left else "removed" if key not in right else "matched"
        zones.append(dict(name=key[0], file=key[1], line=key[2], kind=kind,
                          **{k: delta(left.get(key, {}).get(k), right.get(key, {}).get(k))
                             for k in ("n", "total", "self")}))
    code, verdict = 0, "descriptive"
    if budget is not None:
        if reasons:
            code, verdict = 4, "inconclusive"
        elif Decimal(str(p95["after"])) * 100 > Decimal(str(p95["before"])) * (100 + Decimal(str(budget))):
            code, verdict = 3, "exceeded"
        else:
            verdict = "within"
    keys = ("trace", "sha256", "manifest", "exporter")
    return code, dict(before={k: before[k] for k in keys}, after={k: after[k] for k in keys},
                      warmup=before["warmup"], changes=changes, zones=zones, reasons=reasons,
                      comparable=not reasons, budget=budget, verdict=verdict)
