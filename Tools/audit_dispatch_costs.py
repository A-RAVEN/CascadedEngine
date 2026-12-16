"""Collect or replay ThreadManager queue latency and producer allocation diagnostics."""

import argparse
from collections import Counter, defaultdict
from datetime import datetime, timezone
import gzip
from hashlib import sha256
from html import escape
import json
from pathlib import Path
import platform
import re
from statistics import median
import subprocess
import sys
import tempfile
import zlib

from run_task_bench import BIN, clean_env
from task_bench_report import is_int, parse_json, percentile


WORKERS = (1, 4)
VARIANTS = {"single": "逐项提交", "batch": "整批提交"}
SIZES = (1, 8, 32, 128, 512)
LATENCY_EXE = "TaskLatency.exe"
ALLOC_EXE = "TaskDispatchAlloc.exe"
LATENCY_CASES = {
    "latency-idle-shared": ("空闲共享队列", "worker", 1),
    "latency-idle-dedicated": ("空闲专用队列", "dedicated", 1),
    "latency-producers": ("四生产者共享队列", "worker", 64),
}
STAGES = {
    "scheduler": "创建调度器",
    "create": "创建任务",
    "publish": "提交",
    "join": "等待汇合",
    "release": "释放调度器",
}
TIMESTAMPS = ("create_ns", "submit_ns", "enqueue_ns", "start_ns", "callback_end_ns", "end_ns", "join_ns")
LATENCY_RUNS = tuple((workers, trial) for workers in WORKERS for trial in range(1, 6))
ALLOC_RUNS = tuple((workers, trial, variant) for workers in WORKERS for trial in range(1, 4) for variant in VARIANTS)
LATENCY_COUNTS = {(case, round_number): tasks for case, (_, _, tasks) in LATENCY_CASES.items()
                  for round_number in range(24)}
ALLOC_SAMPLES = {(size, round_number) for size in SIZES for round_number in range(38)}


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def run_process(binary, *arguments, prefix):
    command = [str(binary), *(str(arg) for arg in arguments)]
    try:
        result = subprocess.run(command, cwd=binary.parent, env=clean_env(), capture_output=True, timeout=60)
    except subprocess.TimeoutExpired as error:
        stage = (error.stderr or error.stdout or b"")[-1000:].decode("utf-8", "replace")
        raise ValueError(f"{binary.name} {arguments} timed out\n{stage}") from error
    stage = result.stderr[-2000:].decode("utf-8", "replace") or result.stdout[-1000:].decode("utf-8", "replace")
    require(result.returncode == 0, f"{binary.name} {arguments} exit={result.returncode}\n{stage}")
    # Module registration can leave a color escape immediately before a structured row.
    output = re.sub(rb"\x1b\[[0-9;]*m", b"", result.stdout)
    rows = []
    for index, line in enumerate(output.splitlines(), 1):
        if line.startswith(prefix):
            payload = line if prefix == b"{" else line[len(prefix):]
            try:
                row = parse_json(payload)
                require(isinstance(row, dict), "row must be an object")
            except ValueError as error:
                raise ValueError(f"{binary.name} {arguments} output line {index}: {error}") from error
            rows.append(row)
    require(rows, f"{binary.name} {arguments} returned no structured rows")
    return rows


def collect(bin_dir):
    latency = bin_dir / LATENCY_EXE
    alloc = bin_dir / ALLOC_EXE
    binaries = {path.name: digest(path) for path in (latency, alloc)}
    data = {
        "format": 1,
        "binaries": binaries,
        "machine": " / ".join(part for part in (platform.processor(), platform.platform()) if part),
        "utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "latency": [],
        "allocations": [],
    }
    for workers, trial in LATENCY_RUNS:
        rows = run_process(latency, workers, prefix=b"{")
        retained = [row for row in rows if row.get("case") in LATENCY_CASES]
        latency_process(retained, workers)
        data["latency"].append(dict(workers=workers, trial=trial, rows=retained))
        print(f"latency: {workers} workers, process {trial}/5", flush=True)
    for workers, trial, variant in ALLOC_RUNS:
        rows = run_process(alloc, workers, variant, prefix=b"DISPATCH_ALLOC ")
        allocation_process(rows, workers, variant)
        data["allocations"].append(dict(workers=workers, trial=trial, variant=variant, rows=rows))
        print(f"allocations: {workers} workers, {variant}, process {trial}/3", flush=True)
    require(binaries == {path.name: digest(path) for path in (latency, alloc)}, "diagnostic binaries changed during capture")
    return data


def latency_process(rows, workers):
    values = defaultdict(list)
    rounds = Counter()
    identities = set()
    os_by_worker = {}
    for row in rows:
        case = row["case"]
        task_id, round_number, worker, os_thread = (row[field] for field in ("id", "round", "thread", "os_thread"))
        require(case in LATENCY_CASES, f"unexpected latency case {case}")
        label = f"{case} round={round_number} task={task_id}"
        require(row["phase"] == "stable" and all(is_int(row[field]) for field in ("n", "checksum", "workers"))
                and (row["n"], row["checksum"], row["workers"]) == (1, 1, workers), f"{label}: invalid workload")
        require(is_int(round_number) and round_number < 24, f"{label}: invalid round")
        require(is_int(task_id) and task_id not in identities, f"{label}: duplicate or invalid task ID")
        identities.add(task_id)

        queue = LATENCY_CASES[case][1]
        require(row["queue"] == queue and is_int(worker, 1) and worker <= workers, f"{label}: task outside queue budget")
        require(queue != "dedicated" or worker == 1, f"{label}: dedicated task ran off worker 1")
        require(is_int(os_thread, 1) and os_by_worker.setdefault(worker, os_thread) == os_thread,
                f"{label}: invalid or changed OS thread")

        timestamps = [row[field] for field in TIMESTAMPS]
        returned = row["return_ns"]
        require(all(is_int(tick, 1) for tick in (*timestamps, returned)) and timestamps == sorted(timestamps)
                and row["submit_ns"] <= returned <= row["join_ns"], f"{label}: invalid timeline")
        require(all(is_int(row[field]) and row[field] == 0
                    for field in ("predecessor_end_ns", "handoff_ns", "parent_id")), f"{label}: unexpected dependency")
        elapsed = row["start_ns"] - row["enqueue_ns"]
        require(is_int(row["ns"]) and row["ns"] == elapsed, f"{label}: queue delay differs from timestamps")

        values[case].append(elapsed)
        rounds[case, round_number] += 1
    require(len(set(os_by_worker.values())) == len(os_by_worker), "multiple worker indices share one OS thread")
    require(rounds == LATENCY_COUNTS, "each latency case needs 24 rounds with 1, 1, or 64 tasks respectively")
    samples = {case: sorted(case_values) for case, case_values in values.items()}
    return {case: (percentile(vals, 50), percentile(vals, 95)) for case, vals in samples.items()}


def allocation_process(rows, workers, variant):
    batches = {}
    for row in rows:
        size, round_number = row["n"], row["round"]
        label = f"{variant} n={size} round={round_number}"
        require(is_int(row["workers"]) and row["workers"] == workers and row["variant"] == variant,
                f"{label}: worker or variant differs from process")
        require(is_int(size, 1) and is_int(round_number) and (size, round_number) in ALLOC_SAMPLES,
                f"{label}: invalid size or round")
        require(is_int(row["checksum"]) and row["checksum"] == size * (size + 1) // 2, f"{label}: wrong checksum")
        require((size, round_number) not in batches, f"{label}: duplicate sample")
        counters = {}
        for stage in STAGES:
            counts = row[stage]
            require(isinstance(counts, list) and len(counts) == 2 and all(is_int(value) for value in counts),
                    f"{label}: invalid allocation counters for {stage}")
            calls, requested_bytes = counts
            require(calls or requested_bytes == 0, f"{label}: {stage} recorded bytes with no allocation")
            counters[stage] = counts
        batches[size, round_number] = counters
    require(batches.keys() == ALLOC_SAMPLES, "each allocation process needs 38 rounds for each task size")
    return {
        (size, phase, stage): tuple(median(batches[size, round_number][stage][column] for round_number in selected)
                                     for column in (0, 1))
        for size in SIZES
        for phase, selected in (("cold", (0,)), ("stable", range(6, 38)))
        for stage in STAGES
    }


def ordered_runs(records, keys, expected):
    require(isinstance(records, list) and len(records) == len(expected), f"wrong number of {keys} processes")
    for record, combination in zip(records, expected):
        actual = tuple(record[field] for field in keys)
        require(actual == combination and all(type(a) is type(b) for a, b in zip(actual, combination)),
                f"expected process {combination}, got {actual}")
        rows = record["rows"]
        require(isinstance(rows, list) and all(isinstance(row, dict) for row in rows), f"{combination}: invalid samples")
        yield combination, rows


def summarize(data):
    require(is_int(data["format"], 1) and data["format"] == 1, "unsupported evidence version")
    require(all(isinstance(data[key], str) and data[key] for key in ("machine", "utc")), "missing capture identity")
    binaries = data["binaries"]
    require(isinstance(binaries, dict) and binaries.keys() == {LATENCY_EXE, ALLOC_EXE}
            and all(isinstance(value, str) and re.fullmatch(r"[0-9a-f]{64}", value) for value in binaries.values()),
            "invalid diagnostic SHA-256 manifest")

    latency_values = defaultdict(list)
    identities = {}
    for (workers, trial), rows in ordered_runs(data["latency"], ("workers", "trial"), LATENCY_RUNS):
        try:
            values = latency_process(rows, workers)
            task_identity = {(row["case"], row["round"], row["id"]) for row in rows}
            require(task_identity == identities.setdefault(workers, task_identity), "task identities differ across processes")
        except (KeyError, TypeError, ValueError) as error:
            raise ValueError(f"latency workers={workers} trial={trial}: {error}") from error
        for case, quantiles in values.items():
            latency_values[workers, case].append(quantiles)

    allocation_values = defaultdict(list)
    keys = ("workers", "trial", "variant")
    for (workers, trial, variant), rows in ordered_runs(data["allocations"], keys, ALLOC_RUNS):
        try:
            values = allocation_process(rows, workers, variant)
        except (KeyError, TypeError, ValueError) as error:
            raise ValueError(f"allocation workers={workers} {variant} trial={trial}: {error}") from error
        for (size, phase, stage), counts in values.items():
            allocation_values[workers, variant, size, phase, stage].append(counts)

    def across_processes(values):
        return {key: tuple(median(column) for column in zip(*observations)) for key, observations in values.items()}

    return across_processes(latency_values), across_processes(allocation_values), latency_values


STYLE = """
* { box-sizing: border-box }
body { margin: 0; background: #f2f5f5; color: #19272c; font: 16px/1.55 system-ui, sans-serif }
header { padding: 2rem max(1rem, calc((100% - 1040px)/2)); background: #103737; color: #fff }
h1 { margin: 0; font-size: clamp(1.65rem, 5vw, 2.6rem) }
main { max-width: 1072px; margin: auto; padding: 1rem }
section { background: #fff; border: 1px solid #d2dddd; border-radius: .55rem; margin: 1rem 0; padding: 1rem 1.25rem }
h2, h3 { margin: .25rem 0 .65rem; color: #103737 }
p { margin: .5rem 0 }
details { margin-top: 1rem }
summary { cursor: pointer; font-weight: 650 }
.scroll { overflow-x: auto }
table { width: 100%; border-collapse: collapse; font-size: .88rem; font-variant-numeric: tabular-nums }
th, td { padding: .35rem .5rem; border-bottom: 1px solid #d2dddd; text-align: left; vertical-align: top }
thead th { background: #e3eeee }
tbody tr:nth-child(even) { background: #f4f8f8 }
td.pair { white-space: nowrap }
code { overflow-wrap: anywhere }
.plot { display: flex; align-items: center; gap: .5rem; min-width: 8rem }
.track { width: 8rem; height: .5rem; background: #e3eeee }
.bar { display: block; height: 100%; background: #1a776d }
"""


def number(value):
    return f"{value:,.1f}".removesuffix(".0")


def latency_rows(latency, details):
    scale = max(pair[1] for pair in latency.values()) or 1
    for workers in WORKERS:
        for case, (label, _, per_round) in LATENCY_CASES.items():
            p50, p95 = latency[workers, case]
            width = 100 * p95 / scale
            process_values = " · ".join(f"{number(a)}/{number(b)}" for a, b in details[workers, case])
            yield (f"<tr><td>{workers}</td><td>{label}</td><td>{24 * per_round:,}</td>"
                   f"<td>{number(p50)}</td><td><span class='plot'><span class='track' aria-hidden='true'>"
                   f"<span class='bar' style='width:{width:.3f}%'></span></span>{number(p95)}</span></td>"
                   f"<td>{process_values}</td></tr>")


def allocation_table(allocations, phase):
    stage_headers = "".join(f"<th scope='col'>{stage}</th>" for stage in STAGES.values())
    parts = ["<div class='scroll'><table><thead><tr><th scope='col'>后台线程</th><th scope='col'>任务数</th>"
             f"<th scope='col'>提交方式</th>{stage_headers}</tr></thead><tbody>"]
    for workers in WORKERS:
        for size in SIZES:
            for variant, name in VARIANTS.items():
                parts.append(f"<tr><td>{workers}</td><td>{size}</td><td>{name}</td>")
                for stage in STAGES:
                    calls, requested_bytes = allocations[workers, variant, size, phase, stage]
                    parts.append(f"<td class='pair'>{number(calls)} / {number(requested_bytes)}</td>")
                parts.append("</tr>")
    parts.append("</tbody></table></div>")
    return "".join(parts)


def report(data, latency, allocations, details):
    sections = [
        "<!doctype html><html lang='zh-Hans'><head><meta charset='utf-8'>"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>"
        f"<title>任务提交成本审计</title><style>{STYLE}</style></head><body>"
        "<header><h1>任务提交成本审计</h1><p>后台队列延迟与生产者分配</p></header><main>",
        "<section><h2>运行身份</h2>"
        f"<p>采集机器 <code>{escape(data['machine'])}</code></p>"
        f"<p>采集时间 <code>{escape(data['utc'])}</code></p><ul>",
    ]
    for binary, checksum in sorted(data["binaries"].items()):
        sections.append(f"<li>{binary} SHA-256 <code>{checksum}</code></li>")
    sections.extend((
        "</ul></section>",
        "<section><h2>队列延迟</h2>"
        "<p>延迟为实际入队至任务开始的单调时钟差，包含队列同步、分派与操作系统调度。"
        "空闲场景在提交前观察后台线程进入空闲；多生产者场景同时启动四个提交者，每人提交 16 项。"
        "这些数据无法单独量化内核唤醒。</p>"
        "<p>每种线程预算使用五个独立进程，每个场景在每进程内完成 24 轮。"
        "先按最近秩求各进程的 P50 与 P95，再取进程间中位数。"
        "空闲场景每进程只有 24 个样本，P95 仅作描述。条形使用共同的 P95 比例尺。</p>"
        "<div class='scroll'><table><thead><tr><th scope='col'>后台线程</th><th scope='col'>场景</th>"
        "<th scope='col'>每进程样本</th><th scope='col'>P50（ns）</th><th scope='col'>P95（ns）</th>"
        "<th scope='col'>各进程 P50 / P95（ns）</th></tr></thead><tbody>",
        "".join(latency_rows(latency, details)),
        "</tbody></table></div></section>",
        "<section><h2>生产者分配</h2>"
        "<p>两种方式先创建同量后台任务，再逐项提交或一次提交整个显式列表，最后执行相同的等待与释放。"
        "每种预算与方式使用三个独立进程，每个任务规模包含一次首轮、五次预热及 32 次稳定批次。</p>"
        "<p>每格为请求次数 / 请求字节，先求每进程的中位数，再取三个进程的中位数。"
        "首轮每进程使用一批，稳定阶段排除首轮和预热。计数涵盖生产者线程的普通与对齐 C++ new，"
        "范围不含后台线程、跨 DLL 和其他分配入口。请求字节与实际堆占用使用不同计量边界。</p>",
        "<h3>稳定阶段</h3>", allocation_table(allocations, "stable"),
        "<details><summary>首轮</summary>", allocation_table(allocations, "cold"), "</details></section>",
        "<section><h2>复算范围</h2>"
        "<p>离线证据保存在 <code>dispatch.json.gz</code>。两种诊断分别启动独立进程，"
        "延迟观察和分配钩子会改变短任务开销。提交耗时及收益判断需要与无诊断钩子的计时实验合看。</p>"
        "</section></main></body></html>\n",
    ))
    return "".join(sections)


def save(directory, html, data=None):
    directory.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="dispatch-staging-", dir=directory) as temporary:
        staging = Path(temporary)
        page = staging / "dispatch.html"
        page.write_text(html, encoding="utf-8")
        if data is not None:
            archive = staging / "dispatch.json.gz"
            with gzip.open(archive, "wt", encoding="utf-8") as stream:
                json.dump(data, stream, ensure_ascii=False, separators=(",", ":"), allow_nan=False)
            archive.replace(directory / archive.name)
        page.replace(directory / page.name)


def print_summary(latency, allocations, path):
    for workers in WORKERS:
        for case in LATENCY_CASES:
            p50, p95 = latency[workers, case]
            print(f"{workers} workers {case}: P50 {number(p50)} ns, P95 {number(p95)} ns")
        for size in (128, 512):
            counts = []
            for variant in VARIANTS:
                calls, requested = allocations[workers, variant, size, "stable", "publish"]
                counts.append(f"{variant} {number(calls)} calls, {number(requested)} B")
            print(f"{workers} workers n={size} stable publish: " + "; ".join(counts))
    print(f"PASS {len(LATENCY_RUNS)} latency and {len(ALLOC_RUNS)} allocation processes -> {path}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence_dir", type=Path, help="directory containing dispatch.json.gz and dispatch.html")
    parser.add_argument("--replay", action="store_true", help="validate the raw archive and rebuild the HTML offline")
    parser.add_argument("--bin", type=Path, default=BIN, help=f"diagnostic executable directory (default: {BIN})")
    args = parser.parse_args()
    directory = args.evidence_dir.resolve()
    raw = directory / "dispatch.json.gz"
    try:
        if args.replay:
            with gzip.open(raw, "rb") as stream:
                data = parse_json(stream.read())
        else:
            require(not raw.exists(), f"{raw} already exists; use --replay or a new evidence directory")
            data = collect(args.bin.resolve())
        latency, allocations, details = summarize(data)
        save(directory, report(data, latency, allocations, details), None if args.replay else data)
        print_summary(latency, allocations, directory / "dispatch.html")
    except (OSError, EOFError, KeyError, TypeError, ValueError, zlib.error) as error:
        print(f"FAIL {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
