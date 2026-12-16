"""Validate and summarize paired task benchmarks using Python 3's standard library."""

import argparse
from collections import Counter, defaultdict
import gzip
from html import escape
import json
import math
from pathlib import Path
import re
from statistics import median
import sys
import tempfile
import zlib


QUANTILES = (50, 95, 99)
MIN_SAMPLES = {50: 1, 95: 20, 99: 100}
CONDITIONS = ("machine", "config", "affinity", "seed", "capture")
MODES = {"throughput": "原生吞吐", "latency": "原生逐任务延迟", "managed": "托管任务"}
PHASES = {"cold": "首轮", "warmup": "预热", "stable": "稳定"}
GROUP_FIELDS = ("mode", "workers", "case", "n", "phase")
METRICS = {
    "wall_ns": ("ns", "lower", "primary", "整批墙钟", "批次计时起点至该批工作完成"),
    "ns_per_item": ("ns/项", "lower", "context", "每项摊销", "整批墙钟除以项数"),
    "items_per_second": ("项/s", "higher", "context", "吞吐", "项数除以整批墙钟"),
    "queue_ns": ("ns", "lower", "primary", "排队", "实际入队至回调开始"),
    "creation_to_submit_ns": ("ns", "lower", "context", "创建至提交", "单项创建前至满足提交前置条件前。可能含其他任务的建图时间"),
    "submit_to_enqueue_ns": ("ns", "lower", "context", "提交至入队", "满足提交前置条件前至实际入队。可能含未完成依赖的等待"),
    "execute_ns": ("ns", "lower", "guard", "执行跨度", "回调开始至任务结束。嵌套任务可含内部等待"),
    "callback_ns": ("ns", "lower", "context", "回调跨度", "回调开始至回调体结束"),
    "handoff_ns": ("ns", "lower", "guard", "依赖交接", "最后一个前置任务结束至后继开始"),
    "return_after_end": ("次/项", "lower", "context", "投递返回前完成", "回调先于投递返回即记为 1"),
    "main_participated": ("次/批", "lower", "context", "主线程参与", "主线程参与校验批次即记为 1"),
    "validation_threads": ("线程", "lower", "context", "校验线程数", "计时外覆盖校验批次内的不同任务执行线程"),
    "allocated_caller_bytes": ("B", "lower", "context", "调用线程分配", "托管批次计时边界之内调用线程的分配量"),
    "allocated_process_bytes": ("B", "lower", "guard", "进程分配", "托管批次计时边界之内全进程所有线程的分配量"),
    "gc_gen0": ("次", "lower", "context", "第 0 代 GC", "托管批次计时边界之内全进程的 GC 计数差"),
    "gc_gen1": ("次", "lower", "context", "第 1 代 GC", "托管批次计时边界之内全进程的 GC 计数差"),
    "gc_gen2": ("次", "lower", "context", "第 2 代 GC", "托管批次计时边界之内全进程的 GC 计数差"),
    "cancel_ns": ("ns", "lower", "guard", "请求取消", "停止接纳至场景分离并发出取消请求"),
}
ALLOCATION_FIELDS = ("allocated_caller_bytes", "allocated_process_bytes", "gc_gen0", "gc_gen1", "gc_gen2")
CLOSE_FIELDS = ("admitted", "succeeded", "failed", "canceled", "rejected", "retained",
                "running", "managed_operations", "stale_writes", "cancel_ns")
LATENCY_BOUNDARIES = ("create_ns", "submit_ns", "join_ns")
for _field, _label in zip(CLOSE_FIELDS[:-1], (
    "已接纳", "成功", "失败", "已取消", "拒绝", "剩余引用", "在途回调", "托管操作", "失效场景写入",
)):
    METRICS[_field] = ("个", "lower", "context", _label, "托管关闭后的计数")
DECISIONS = {
    "noise": "同版波动",
    "insufficient": "证据不足",
    "improvement": "收益",
    "regression": "回退",
    "inconclusive": "不确定",
    "descriptive": "描述",
}


class InvalidSamples(ValueError):
    pass


def require(condition, reason):
    if not condition:
        raise InvalidSamples(reason)


def is_int(value, minimum=0):
    return type(value) is int and minimum <= value <= 2**64 - 1


def parse_json(line):
    def unique_object(pairs):
        obj = {}
        for key, value in pairs:
            require(key not in obj, f"duplicate JSON key {key!r}")
            obj[key] = value
        return obj

    def reject_constant(value):
        raise InvalidSamples(f"invalid JSON constant {value}")

    return json.loads(line, object_pairs_hook=unique_object, parse_constant=reject_constant)


def validate_row(row, mode, workers):
    require(isinstance(row, dict), "sample row must be an object")
    require(isinstance(row.get("case"), str) and row["case"].strip(), "invalid case name")
    require(isinstance(row.get("phase"), str) and row["phase"] in PHASES, "invalid phase")
    require(is_int(row.get("n"), 1), "invalid work size n")
    require(is_int(row.get("ns")), "invalid duration ns")
    require(is_int(row.get("checksum"), -(2**63)), "missing or invalid checksum")
    require(is_int(row.get("workers")) and row["workers"] == workers, "row worker count differs from process")
    if "loops" in row or "elapsed_ns" in row:
        loops, elapsed = row.get("loops"), row.get("elapsed_ns")
        require(is_int(loops, 1) and is_int(elapsed) and row["ns"] == (elapsed + loops // 2) // loops,
                "invalid normalized batch duration or iteration count")
    if "checked_main" in row or "checked_threads" in row:
        require(type(row.get("checked_main")) is int and row["checked_main"] in (0, 1),
                "invalid checked_main flag")
        threads = row.get("checked_threads")
        require(isinstance(threads, list) and threads and all(is_int(thread, 1) for thread in threads),
                "missing or invalid checked_threads")
        require(len(set(threads)) == len(threads), "duplicate validation thread ID")
    if mode == "managed" and row["case"] == "cs-close":
        require(all(is_int(row.get(field)) for field in CLOSE_FIELDS), "missing or invalid close audit")
        require(row["admitted"] == row["n"] == row["succeeded"] + row["failed"] + row["canceled"],
                "managed close leaves accepted work unsettled")
        require(all(row[field] == 0 for field in ("retained", "running", "managed_operations", "stale_writes")),
                "managed close retains work or writes to a detached scene")
        require(row["cancel_ns"] <= row["ns"], "cancellation request exceeds shutdown duration")
    elif mode == "managed" and any(field in row for field in ALLOCATION_FIELDS):
        require(all(is_int(row.get(field)) for field in ALLOCATION_FIELDS), "missing or invalid allocation/GC audit")
        require(row["allocated_caller_bytes"] <= row["allocated_process_bytes"],
                "caller allocation exceeds process allocation")
    if mode == "latency":
        require(row["n"] == 1, "latency row must describe one task")
        require(is_int(row.get("id")) and is_int(row.get("thread")) and row["thread"] <= workers,
                "invalid task ID or worker index")
        enqueue, start, end = (row.get(field) for field in ("enqueue_ns", "start_ns", "end_ns"))
        require(all(is_int(t) for t in (enqueue, start, end)), "invalid task timestamp")
        require(enqueue <= start <= end and row["ns"] == start - enqueue, "invalid task timeline or queue duration")
        if "callback_end_ns" in row:
            require(is_int(row["callback_end_ns"]) and start <= row["callback_end_ns"] <= end,
                    "callback end outside task timeline")
        if "return_ns" in row:
            require(is_int(row["return_ns"]), "invalid submit return timestamp")
        if any(field in row for field in LATENCY_BOUNDARIES):
            fields = (*LATENCY_BOUNDARIES, "return_ns")
            require(all(is_int(row.get(field)) for field in fields), "invalid create, submit or join timestamp")
            create, submit, join, returned = (row[field] for field in fields)
            require(create <= submit <= enqueue <= end <= join and submit <= returned <= join,
                    "invalid create, submit, return or join ordering")
        if "predecessor_end_ns" in row or "handoff_ns" in row:
            require(is_int(row.get("predecessor_end_ns")) and is_int(row.get("handoff_ns")),
                    "invalid dependency handoff timestamp")
            predecessor = row["predecessor_end_ns"]
            require(predecessor <= enqueue and row["handoff_ns"] == (start - predecessor if predecessor else 0),
                    "invalid dependency handoff duration")
        if "queue" in row:
            queue = row["queue"]
            require(isinstance(queue, str) and queue, "invalid latency queue kind")
            require(queue != "worker" or row["thread"] > 0, "worker queue ran on main thread")
            require(queue != "dedicated" or row["thread"] == 1, "dedicated queue used another thread")
            require(queue != "isolated" or row["thread"] == int(workers != 0), "isolated queue used another thread")


def validate_process(process):
    require(isinstance(process, dict), "process must be an object")
    require(is_int(process.get("pair")), "invalid pair number")
    side = process.get("side")
    require(side in ("a", "b"), "invalid side")
    require(is_int(process.get("order")) and process["order"] == (process["pair"] + (side == "b")) % 2,
            "order must alternate A/B on even pairs and B/A on odd pairs")
    for field, pattern in (("version", r"[0-9a-fA-F]{7,64}"), ("binary", r"[0-9a-fA-F]{64}")):
        require(isinstance(process.get(field), str) and re.fullmatch(pattern, process[field]),
                f"invalid {field} digest")
    for field in ("machine", "config", "affinity"):
        require(isinstance(process.get(field), str) and process[field].strip(), f"invalid {field}")
    require(process.get("capture") == "off", "paired comparisons require capture=off")
    require(is_int(process.get("workers")), "invalid worker count")
    require(is_int(process.get("seed")), "invalid seed")
    mode = process.get("mode")
    require(isinstance(mode, str) and mode in MODES, "invalid mode")
    rows = process.get("rows")
    require(isinstance(rows, list) and rows, "process has no samples")
    groups = defaultdict(list)
    tasks = {}
    worker_threads = {}
    for index, row in enumerate(rows, 1):
        try:
            validate_row(row, mode, process["workers"])
            if mode == "latency":
                require(row["id"] not in tasks, f"duplicate task ID {row['id']}")
                tasks[row["id"]] = row
                if "os_thread" in row:
                    require(is_int(row["os_thread"], 1), "invalid OS thread ID")
                    thread = worker_threads.setdefault(row["thread"], row["os_thread"])
                    require(thread == row["os_thread"], "worker index changed OS thread")
        except InvalidSamples as exc:
            raise InvalidSamples(f"row {index}: {exc}") from exc
        groups[row["case"], row["n"], row["phase"]].append(row)
    require(len(set(worker_threads.values())) == len(worker_threads), "worker indices share an OS thread")
    for row in tasks.values():
        if row.get("parent_id"):
            parent = tasks.get(row["parent_id"])
            require(parent and parent is not row and parent["start_ns"] <= row["create_ns"]
                    and row["end_ns"] <= parent["end_ns"], f"invalid parent span for task {row['id']}")
    return groups


def read_samples(path):
    conditions = None
    identities = {side: {"version": None, "binaries": {}} for side in ("a", "b")}
    processes = {}
    expected = {}
    with gzip.open(path, "rt", encoding="utf-8") as samples:
        for line_number, line in enumerate(samples, 1):
            try:
                process = parse_json(line)
                groups = validate_process(process)
                pair, side, mode, workers = (process[field] for field in ("pair", "side", "mode", "workers"))
                key = pair, side, mode, workers
                require(key not in processes, f"duplicate process {key}")
                trial_conditions = {field: process[field] for field in CONDITIONS}
                if conditions is None:
                    conditions = trial_conditions
                for field in CONDITIONS:
                    require(trial_conditions[field] == conditions[field], f"{field} differs between processes")
                identity = identities[side]
                version = process["version"].lower()
                if identity["version"] is None:
                    identity["version"] = version
                require(version == identity["version"], f"side {side} mixes versions")
                binary = process["binary"].lower()
                require(binary == identity["binaries"].setdefault(mode, binary), f"side {side} mixes {mode} binaries")
                signature = work_signature(groups)
                compare_work(signature, expected.setdefault((mode, workers), signature))
                processes[key] = groups
            except ValueError as exc:
                raise InvalidSamples(f"{path.name}:{line_number}: {exc}") from exc

    pairs = sorted({key[0] for key in processes})
    require(len(pairs) >= 5, f"at least five independent pairs required, found {len(pairs)}")
    require(all(pair == index for index, pair in enumerate(pairs)), "pair numbers must be consecutive starting at 0")
    for mode, workers in sorted(expected):
        for pair in pairs:
            for side in ("a", "b"):
                require((pair, side, mode, workers) in processes,
                        f"missing process pair={pair} side={side} mode={mode} workers={workers}")
                if mode == "latency":
                    compare_tasks(processes[pair, side, mode, workers], processes[0, "a", mode, workers])
    same_version = identities["a"]["version"] == identities["b"]["version"]
    if same_version:
        require(identities["a"]["binaries"] == identities["b"]["binaries"], "same version requires identical binaries")
    return processes, expected, pairs, conditions, identities, same_version


def work_signature(groups):
    return {key: Counter((row["checksum"], row.get("loops", 1)) for row in rows) for key, rows in groups.items()}


def compare_work(signature, expected):
    missing = sorted(expected.keys() - signature.keys())
    unexpected = sorted(signature.keys() - expected.keys())
    require(not (missing or unexpected), f"workload differs, missing {missing[:3]}, unexpected {unexpected[:3]}")
    for key, counts in signature.items():
        require(sum(counts.values()) == sum(expected[key].values()), f"sample count differs for {key}")
        require(counts == expected[key], f"checksum or batch loop count differs for {key}")


def compare_tasks(groups, reference):
    def task_work(rows):
        return {row["id"]: (row["checksum"], row.get("round"), row.get("queue"), row.get("parent_id")) for row in rows}

    for key, rows in groups.items():
        require(task_work(rows) == task_work(reference[key]), f"task identities differ for {key}")


def include_metric(metrics, rows, field, name=None):
    values = [row[field] for row in rows if field in row]
    if values:
        require(len(values) == len(rows), f"incomplete {field} samples for {rows[0]['case']}")
        metrics[name or field] = values


def metric_samples(rows, mode):
    if mode == "latency":
        metrics = {
            "queue_ns": [row["ns"] for row in rows],
            "execute_ns": [row["end_ns"] - row["start_ns"] for row in rows],
        }
        if any("callback_end_ns" in row for row in rows):
            require(all("callback_end_ns" in row for row in rows), "incomplete callback end samples")
            metrics["callback_ns"] = [row["callback_end_ns"] - row["start_ns"] for row in rows]
        if any("create_ns" in row for row in rows):
            require(all("create_ns" in row for row in rows), "incomplete task boundary samples")
            metrics["creation_to_submit_ns"] = [row["submit_ns"] - row["create_ns"] for row in rows]
            metrics["submit_to_enqueue_ns"] = [row["enqueue_ns"] - row["submit_ns"] for row in rows]
        if any("return_ns" in row for row in rows):
            require(all("return_ns" in row for row in rows), "incomplete submit return samples")
            metrics["return_after_end"] = [int(row["end_ns"] < row["return_ns"]) for row in rows]
        handoffs = [row["handoff_ns"] for row in rows if row.get("predecessor_end_ns")]
        if handoffs:
            metrics["handoff_ns"] = handoffs
        return metrics
    metrics = {"wall_ns": [row["ns"] for row in rows]}
    if mode == "managed" and rows[0]["case"] == "cs-close":
        for field in CLOSE_FIELDS:
            include_metric(metrics, rows, field)
        return metrics
    metrics.update({
        "ns_per_item": [row["ns"] / row["n"] for row in rows],
        "items_per_second": [row["n"] * 1e9 / row["ns"] for row in rows if row["ns"] > 0],
    })
    include_metric(metrics, rows, "checked_main", "main_participated")
    if "main_participated" in metrics:
        metrics["validation_threads"] = [len(row["checked_threads"]) for row in rows]
    for field in ALLOCATION_FIELDS:
        include_metric(metrics, rows, field)
    return metrics


def percentile(ordered, percentile_number):
    return ordered[(percentile_number * len(ordered) + 99) // 100 - 1] if ordered else None


def distribution(values):
    ordered = sorted(values)
    return {"count": len(ordered), **{f"p{q}": percentile(ordered, q) for q in QUANTILES}}


def group_key(group):
    return tuple(group[field] for field in GROUP_FIELDS)


def read_noise(path, conditions):
    noise = parse_json(path.read_text(encoding="utf-8"))
    require(isinstance(noise, dict) and noise.get("schema_version") == 1 and noise.get("comparison") == "same-version",
            "noise summary must use schema 1 and measure the same version")
    require(noise.get("conditions") == conditions, "noise and candidate conditions differ")
    require(is_int(noise.get("pair_count"), 5), "noise summary needs at least five pairs")
    groups = {}
    try:
        require(noise["identities"]["a"] == noise["identities"]["b"], "noise identities differ")
        for group in noise["groups"]:
            key = group_key(group)
            require(key not in groups, f"duplicate noise group {key}")
            groups[key] = group
    except (KeyError, TypeError) as exc:
        raise InvalidSamples("invalid noise summary structure") from exc
    return groups


def noise_limit(noise_metric, label):
    try:
        limit = noise_metric["change_pct"][label]["noise_p95"]
        valid = limit is None or (type(limit) in (int, float) and math.isfinite(limit) and limit >= 0)
        require(valid, f"invalid noise threshold for {label}")
    except (KeyError, TypeError) as exc:
        raise InvalidSamples(f"missing noise threshold for {label}") from exc
    return limit


def paired_metric(pair_values, metric, phase, sample_count, same_version, noise_metric):
    unit, direction, role, _, _ = METRICS[metric]
    detail = []
    for pair, a_values, b_values in pair_values:
        a = distribution(a_values)
        b = distribution(b_values)
        changes = {}
        for q in QUANTILES:
            label = f"p{q}"
            valid_b = b[label] is not None and (b[label] > 0 or unit not in ("ns", "ns/项"))
            changes[label] = 100 * (b[label] - a[label]) / a[label] if a[label] and valid_b else None
        detail.append({"pair": pair, "a": a, "b": b, "change_pct": changes})

    output = {
        "unit": unit, "direction": direction, "role": role, "pairs": detail,
        "a": {"count": sum(pair["a"]["count"] for pair in detail)},
        "b": {"count": sum(pair["b"]["count"] for pair in detail)},
        "change_pct": {},
    }
    for q in QUANTILES:
        label = f"p{q}"
        for side in ("a", "b"):
            side_values = [pair[side][label] for pair in detail if pair[side][label] is not None]
            output[side][label] = median(side_values) if side_values else None
        changes = [pair["change_pct"][label] for pair in detail if pair["change_pct"][label] is not None]
        middle = median(changes) if changes else None
        complete = len(changes) == len(detail) and all(
            pair[side]["count"] == sample_count for pair in detail for side in ("a", "b")
        )
        noise = None
        if same_version and complete:
            noise = percentile(sorted(abs(change) for change in changes), 95)
        elif noise_metric is not None:
            noise = noise_limit(noise_metric, label)
        same_direction = sum(change * middle > 0 for change in changes) if middle else 0
        decision = "insufficient"
        if complete:
            if phase != "stable" or sample_count < MIN_SAMPLES[q] or role == "context":
                decision = "descriptive"
            elif same_version:
                decision = "noise"
            elif noise is not None:
                decision = "inconclusive"
                if same_direction * 5 >= len(detail) * 4 and abs(middle) > noise:
                    decision = "improvement" if (middle < 0) == (direction == "lower") else "regression"
        output["change_pct"][label] = {
            "median": middle, "noise_p95": noise, "direction_pairs": same_direction, "decision": decision,
        }
    return output


def summarize(path, noise_path=None):
    processes, workload, pairs, conditions, identities, same_version = read_samples(path)
    require(not (same_version and noise_path), "same-version runs calculate their own noise")
    noise_groups = read_noise(noise_path, conditions) if noise_path else None
    results = []
    for (mode, workers), signature in sorted(workload.items()):
        for (case, n, phase), checksum_counts in sorted(signature.items()):
            key = mode, workers, case, n, phase
            group = dict(zip(GROUP_FIELDS, key))
            sample_count = sum(checksum_counts.values())
            group["samples_per_process"] = sample_count
            group["checksums"] = [[checksum, loops, count] for (checksum, loops), count in sorted(checksum_counts.items())]
            metrics = defaultdict(list)
            for pair in pairs:
                a = metric_samples(processes[pair, "a", mode, workers][case, n, phase], mode)
                b = metric_samples(processes[pair, "b", mode, workers][case, n, phase], mode)
                require(a.keys() == b.keys() and (not metrics or a.keys() == metrics.keys()),
                        f"metrics differ for {key} pair={pair}")
                for metric, values in a.items():
                    metrics[metric].append((pair, values, b[metric]))
            noise = None
            if noise_groups is not None:
                require(key in noise_groups, f"no matching noise group for {key}")
                noise = noise_groups[key]
                require(noise.get("samples_per_process") == sample_count and noise.get("checksums") == group["checksums"],
                        f"noise workload or sample count differs for {key}")
                require(isinstance(noise.get("metrics"), dict) and noise["metrics"].keys() == metrics.keys(),
                        f"noise metrics differ for {key}")
            group["metrics"] = {}
            for metric, values in metrics.items():
                metric_count = sample_count
                if metric == "handoff_ns":
                    metric_count = len(values[0][1])
                    require(all(len(a) == len(b) == metric_count for _, a, b in values),
                            f"dependency sample count differs for {key}")
                group["metrics"][metric] = paired_metric(
                    values, metric, phase, metric_count, same_version, noise["metrics"][metric] if noise else None,
                )
            results.append(group)
    return {
        "schema_version": 1,
        "comparison": "same-version" if same_version else "candidate",
        "conditions": conditions,
        "identities": identities,
        "pair_count": len(pairs),
        "groups": results,
    }


STYLE = """
* { box-sizing: border-box }
body { margin: 0; color: #17202a; background: #f0f3f5; font: 16px/1.55 system-ui, sans-serif }
header { background: #122d36; color: white; padding: 2rem max(1rem, calc((100% - 1150px)/2)) }
h1 { font-size: clamp(1.8rem, 5vw, 2.8rem); margin: 0 }
header p { margin: .3rem 0 0; color: #d0eee9 }
main { max-width: 1180px; margin: auto; padding: 1rem }
section { background: white; padding: 1rem 1.25rem; margin: 1rem 0; border: 1px solid #d5dfe3; border-radius: .5rem }
h2 { color: #122d36; margin: .15rem 0 .55rem }
p, ul { margin: .65rem 0 }
details { border-top: 1px solid #d5dfe3; padding: .6rem 0 }
summary { cursor: pointer; font-weight: 650 }
.scroll { overflow-x: auto }
table { width: 100%; border-collapse: collapse; font-variant-numeric: tabular-nums; font-size: .86rem }
th, td { border-bottom: 1px solid #d5dfe3; padding: .3rem .45rem; text-align: left; vertical-align: top }
tbody tr:nth-child(2n) { background: #f7f9fa }
td.number { text-align: right; white-space: nowrap }
td span.value { display: block; white-space: nowrap }
th { background: #e5efef }
code, pre { overflow-wrap: anywhere }
pre { white-space: pre-wrap; margin: .5rem 0; font-size: .9rem }
.bar { display: inline-block; width: 4.5rem; height: .6rem; margin-right: .35rem; position: relative;
       background: linear-gradient(90deg,#e5efef 49%,#63757c 49%,#63757c 51%,#e5efef 51%) }
.bar i { position: absolute; display: block; height: 100%; background: #177466 }
.bar i.plus { left: 50%; background: #8e4d26 }
.bar i.minus { right: 50% }
.caution { color: #804519 }
.good { color: #116457; font-weight: 700 }
.bad { color: #992c1f; font-weight: 700 }
"""


def number(value):
    if value is None:
        return "—"
    return f"{value:,.5g}" if isinstance(value, float) else f"{value:,}"


def pct(value, signed=False):
    if value is None:
        return "—"
    return f"{value:+.3f}%" if signed else f"{value:.3f}%"


def change_bar(value):
    if value is None:
        return "—"
    side = "minus" if value < 0 else "plus"
    width = min(50, abs(value) / 2)
    return f'<span class="bar" aria-hidden="true"><i class="{side}" style="width:{width:.3f}%"></i></span>{pct(value, True)}'


def measurements_table(groups, phase, primary):
    parts = ['<div class="scroll"><table><thead><tr><th scope="col">场景 / 阶段</th><th scope="col">项数</th>'
             '<th scope="col">指标（单位）</th><th scope="col">样本 A / B</th><th scope="col">分位</th>'
             '<th scope="col">A</th><th scope="col">B</th><th scope="col">配对变化</th>'
             '<th scope="col">同版 P95</th><th scope="col">同向对数</th><th scope="col">判定</th></tr></thead><tbody>']
    for group in groups:
        for metric, data in group["metrics"].items():
            unit, _, role, label, boundary = METRICS[metric]
            if phase == "stable" and (role == "primary") != primary:
                continue
            if metric == "wall_ns" and group["case"] == "cs-close":
                label, boundary = "关闭至排空", "开始停止接纳至回调收尾和分发器排空"
            role_name = {"primary": "主要", "guard": "保护", "context": "描述"}[role]
            sample_counts = f'{data["a"]["count"]:,} / {data["b"]["count"]:,}'
            minimum = min(pair[side]["count"] for pair in data["pairs"] for side in ("a", "b"))
            columns = [[] for _ in range(7)]
            for q in QUANTILES:
                quantile = f"p{q}"
                change = data["change_pct"][quantile]
                decision = change["decision"]
                decision_class = {"improvement": "good", "regression": "bad", "insufficient": "caution"}.get(decision, "")
                small = "†" if minimum < MIN_SAMPLES[q] else ""
                delta = change_bar(change["median"]) if phase == "stable" and primary and q == 50 else pct(change["median"], True)
                line = (
                    f"P{q}{small}", number(data["a"][quantile]), number(data["b"][quantile]),
                    delta, pct(change["noise_p95"]), f'{change["direction_pairs"]}/{len(data["pairs"])}',
                    f'<span class="{decision_class}">{DECISIONS[decision]}</span>',
                )
                for column, value in zip(columns, line):
                    column.append(value)
            parts.append(
                f'<tr><td>{escape(group["case"])}<br>{PHASES[phase]}</td><td class="number">{group["n"]}</td>'
                f'<td title="{boundary}">{label}（{unit}）<br>{role_name}</td><td class="number">{sample_counts}</td>'
            )
            for index, column in enumerate(columns):
                cell_class = "number" if 0 < index < len(columns) - 1 else ""
                parts.append(f'<td class="{cell_class}">' + "<br>".join(column) + "</td>")
            parts.append("</tr>")
    parts.append("</tbody></table></div>")
    return "".join(parts)


def boundaries_table(summary):
    active = {metric for group in summary["groups"] for metric in group["metrics"]}
    rows = ['<div class="scroll"><table><thead><tr><th scope="col">指标</th><th scope="col">计量边界'
            '</th><th scope="col">单位</th></tr></thead><tbody>']
    for metric, (unit, _, _, label, boundary) in METRICS.items():
        if metric in active:
            rows.append(f"<tr><td>{label}</td><td>{boundary}</td><td>{unit}</td></tr>")
    rows.append("</tbody></table></div>")
    return "".join(rows)


def render_report(summary, notes, has_noise):
    same_version = summary["comparison"] == "same-version"
    heading = "同版独立进程对照" if same_version else "候选版本配对对照"
    comparison = ("同版 A/B 独立进程提供绝对配对变化的 P95。"
                  if same_version else "候选比较使用匹配的同版噪声。" if has_noise
                  else "本次缺少同版噪声基线，方向性判定证据不足。")
    sections = [
        '<!doctype html><html lang="zh-Hans"><head><meta charset="utf-8">'
        '<meta name="viewport" content="width=device-width,initial-scale=1">'
        f"<title>ThreadManager 调度基准</title><style>{STYLE}</style></head>"
        f"<body><header><h1>ThreadManager 调度基准</h1><p>{heading} · {summary['pair_count']} 对</p></header><main>",
        "<section><h2>运行条件</h2><ul>",
    ]
    labels = {"machine": "机器", "config": "构建", "affinity": "亲和性", "seed": "种子", "capture": "采集"}
    for field, label in labels.items():
        sections.append(f'<li>{label} <code>{escape(str(summary["conditions"][field]))}</code></li>')
    sections.append("</ul><details><summary>版本与二进制 SHA-256</summary><ul>")
    for side, identity in summary["identities"].items():
        sections.append(f'<li>{side.upper()} 版本 <code>{escape(identity["version"])}</code><ul>')
        for mode, digest in identity["binaries"].items():
            sections.append(f"<li>{MODES[mode]} <code>{escape(digest)}</code></li>")
        sections.append("</ul></li>")
    sections.append(
        "</ul></details></section><section><h2>配对规则</h2>"
        f"<p>{comparison}偶数对先 A 后 B，奇数对先 B 后 A。</p>"
        "<p>对每个独立进程按最近秩计算 P50、P95 与 P99，再取同侧进程各分位数的中位数。"
        "配对变化先在进程对内计算 (B − A) ÷ A，再取中位数。"
        "图条以零变化为中心，向左为负，向右为正，达到 ±100% 后截断图长。</p>"
        "<p>稳定阶段至少八成进程对同向，且配对变化中位数的绝对值严格超过同版绝对配对变化的 P95 才判定收益或回退。"
        "主要指标和保护项分别判定。首轮与预热单列。P95 至少需要每进程 20 个样本，"
        "P99 至少需要 100 个，带 † 的值仅供描述。零时间样本处于时钟分辨率边界，"
        "其吞吐或涉及零值的相对时间变化不可用，可用样本数列于表中。</p></section>"
    )
    if notes:
        sections.append(f"<section><h2>实验记录</h2><pre>{escape(notes)}</pre></section>")
    by_run = defaultdict(list)
    for group in summary["groups"]:
        by_run[group["mode"], group["workers"]].append(group)
    for mode, workers in sorted(by_run):
        groups = by_run[mode, workers]
        sections.append(f"<section><h2>{MODES[mode]} · {workers} Worker</h2>")
        for phase, phase_name in PHASES.items():
            available = [group for group in groups if group["phase"] == phase]
            if available:
                opened = " open" if phase == "stable" and workers == 4 else ""
                label = f"{phase_name}主要指标" if phase == "stable" else phase_name
                sections.append(f"<details{opened}><summary>{label} · {len(available)} 个场景和规模组合</summary>")
                sections.append(measurements_table(available, phase, primary=True))
                sections.append("</details>")
                if phase == "stable":
                    sections.append("<details><summary>稳定阶段保护项与派生指标</summary>")
                    sections.append(measurements_table(available, phase, primary=False))
                    sections.append("</details>")
        sections.append("</section>")
    sections.append(
        "<section><h2>测量边界与限制</h2>"
        "<p>每个模式独立采样。原生吞吐和托管批次报告边界墙钟，重复批次按迭代次数归一。"
        "分配与 GC 计数覆盖整个采样窗口。逐项延迟使用带任务标识的时间戳。"
        "嵌套任务的执行跨度可能包含内部等待，各阶段不可相加。逐任务时钟与诊断观察点会扰动短任务，"
        "此处未使用 Tracy 数据判定幅度。锁持有时间、线程唤醒次数、原生分配及独立跨语言费用需要单独的观测。"
        "单次运行的机器、线程容量和亲和性限制结论的适用范围。</p>"
        "<p>托管常规批次包含调度与有序结果整理。关闭墙钟包含停止接纳、取消、已启动回调收尾、"
        "受控闸门释放和分发器排空，样本记录终态及残留计数。</p>"
    )
    sections.append(boundaries_table(summary))
    sections.append("</section>")
    sections.append(
        "<section><h2>离线复算</h2><p>运行条件与逐进程原始样本保存在 <code>samples.jsonl.gz</code>，"
        "各进程分位与配对变化保存在 <code>summary.json</code>。</p>"
        "<pre>python Tools/task_bench_report.py &lt;样本目录&gt;\n"
        "python Tools/task_bench_report.py &lt;候选目录&gt; --noise &lt;同版目录&gt;/summary.json</pre>"
        "</section></main></body></html>\n"
    )
    return "".join(sections)


def write_outputs(directory, summary, html):
    outputs = {
        "summary.json": json.dumps(summary, indent=2, ensure_ascii=False, allow_nan=False) + "\n",
        "report.html": html,
    }
    staged = {}
    try:
        for name, contents in outputs.items():
            with tempfile.NamedTemporaryFile(dir=directory, encoding="utf-8", mode="w", delete=False) as handle:
                staged[name] = Path(handle.name)
                handle.write(contents)
        for name, staged_path in staged.items():
            staged_path.replace(directory / name)
    finally:
        for staged_path in staged.values():
            staged_path.unlink(missing_ok=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="directory containing samples.jsonl.gz")
    parser.add_argument("--noise", type=Path, help="summary.json from a matching same-version run")
    args = parser.parse_args(argv)
    try:
        summary = summarize(args.directory / "samples.jsonl.gz", args.noise)
        notes_path = args.directory / "notes.txt"
        notes = notes_path.read_text(encoding="utf-8") if notes_path.exists() else ""
        write_outputs(args.directory, summary, render_report(summary, notes, args.noise is not None))
    except (OSError, EOFError, ValueError, zlib.error) as exc:
        print(f"task benchmark report: {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
