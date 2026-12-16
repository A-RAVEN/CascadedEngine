"""Run independent execution workload processes or replay their evidence offline."""
import argparse
import gzip
from hashlib import sha256
from html import escape
import json
import math
import os
from pathlib import Path
import platform
import re
import subprocess
import sys

from task_bench_report import DECISIONS, paired_metric, require

ROOT = Path(__file__).resolve().parents[1]
PREFIX = "EXEC_RESULT "


def fingerprint(paths):
    return {name: sha256((ROOT / name).read_bytes()).hexdigest() for name in paths}


def schedule(group):
    baseline, *others = group["variants"]
    require(others and len(set(group["variants"])) == 1 + len(others), "need distinct variants")
    for variant in [baseline, *others]:
        for pair in range(5):
            for side in ([1, 0] if pair % 2 else [0, 1]):
                yield variant, pair, side, variant if side else baseline


def collect(plan):
    before = fingerprint(plan["files"])
    data = dict(plan=plan, files=before, runs=[], cpu=os.getenv("PROCESSOR_IDENTIFIER"),
                system=platform.platform(), base=subprocess.check_output(
                    ["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip())
    for group in plan["groups"]:
        runs = []
        for variant, pair, side, actual in schedule(group):
            cmd = [arg.replace("{variant}", actual) for arg in group["cmd"]]
            # Compare two builds of the same workload without changing its timing code.
            if "executables" in group:
                require(cmd[0] == "{binary}" and set(group["executables"]) == set(group["variants"]),
                        "need one binary per version")
                cmd[0] = group["executables"][actual]
                require(cmd[0] in before, "versioned binary missing from fingerprints")
            env = {key: value.replace("{variant}", actual) for key, value in group.get("env", {}).items()}
            proc = subprocess.run(cmd, cwd=ROOT, env={**os.environ, **env}, capture_output=True, timeout=90)
            # Native module registration can leave an ANSI reset before the first record.
            output = proc.stdout + b"\n" + proc.stderr
            lines = re.sub(r"\x1b\[[0-9;]*m", "", output.decode("utf8", "replace")).splitlines()
            rows = [json.loads(line[len(PREFIX):]) for line in lines if line.startswith(PREFIX)]
            if proc.returncode or not rows:
                raise RuntimeError(f"{cmd} failed ({proc.returncode})\n{lines[-4:]}\n"
                                   + proc.stderr.decode("utf8", "replace")[-1500:])
            if "executables" in group:
                for row in rows:
                    row["workload"], row["variant"] = row["variant"], actual
            index_run(group, rows, actual)
            runs.append([variant, pair, side, actual, rows])
        print(group["name"], group["workers"], "workers", len(runs), "processes", flush=True)
        data["runs"].append(runs)
    require(before == fingerprint(plan["files"]), "inputs changed during measurement")
    return data


def index_run(group, rows, actual):
    result = {}
    for row in rows:
        require(row["workers"] == group["workers"] and row["variant"] == actual, "identity mismatch")
        if "executables" in group:
            require(row["workload"] == group["workload"], "different workload between binaries")
        require(type(row["participants"]) is int and 0 <= row["participants"] <= row["workers"] + 1,
                "invalid participant count")
        key = row["case"], row["n"]
        require(key not in result and row["n"] >= 0 and type(row["checksum"]) in (int, str)
                and row["checksum"] != "", "bad case")
        if "expected" in group:
            require(row["checksum"] == group["expected"][f"{key[0]}/{key[1]}"], "reference checksum mismatch")
        require(isinstance(row["checks"], dict) and row["checks"], "missing correctness evidence")
        for field, expected in group.get("require", {}).items():
            require(row["checks"].get(field) == expected, f"{actual}: unexpected {field}")
        require("total_ns" in row["metrics"], "missing total")
        require(len(row["metrics"]["total_ns"]) >= group.get("min_samples", 1), "too few samples")
        for label, values in row["metrics"].items():
            require(label.endswith(("_ns", "_bytes")) and values and all(
                type(v) in (float, int) and math.isfinite(v) and v >= 0 for v in values), "bad measurement")
        result[key] = row
    require(set(result) == {(k, n) for k, n in group["cases"]}, "incomplete workload")
    return result


def compare(group, runs):
    rows = {}
    signature = None
    for expected, run in zip(schedule(group), runs, strict=True):
        variant, pair, side, actual, samples = run
        require(expected == tuple(run[:4]), "pair order changed")
        batch = index_run(group, samples, actual)
        current = {k: (r["checksum"], {m: len(v) for m, v in r["metrics"].items()}) for k, r in batch.items()}
        if signature is None:
            signature = current
        require(signature == current, "work, checksum or measurement boundaries differ")
        rows[variant, pair, side] = batch
    baseline = group["variants"][0]
    for key, (checksum, counts) in signature.items():
        noise = {}
        for variant in group["variants"]:
            participants = [r[key]["participants"] for (v, _, side), r in rows.items() if v == variant and side]
            for metric, count in counts.items():
                pairs = [(p, *(rows[variant, p, s][key]["metrics"][metric] for s in range(2))) for p in range(5)]
                unit = "allocated_process_bytes" if metric.endswith("_bytes") else "wall_ns"
                phase = "cold" if metric.startswith("first_") else "stable"
                ref = noise.get(metric)
                stats = paired_metric(pairs, unit, phase, count, variant == baseline, ref)
                if variant == baseline:
                    noise[metric] = stats
                else:
                    yield key, variant, metric, checksum, (min(participants), max(participants)), stats


def table(headers, rows):
    return ("<div><table><thead><tr>" + "".join(f"<th>{escape(h)}</th>" for h in headers)
            + "</tr></thead><tbody>" + "".join("<tr>" + "".join(
                f"<td>{escape(str(v))}</td>" for v in row) + "</tr>" for row in rows) + "</tbody></table></div>")


def percent(x):
    return "—" if x is None else f"{x:+.2f}%"


def render(data, intro):
    plan = data["plan"]
    title = escape(plan["title"])
    page = [f'<!doctype html><html lang="zh"><meta charset="utf-8"><meta name="viewport" '
            f'content="width=device-width,initial-scale=1"><title>{title}</title>', """
<style>
body{max-width:1160px;margin:3rem auto;padding:0 4%;font:16px/1.7 system-ui;color:#19384a;background:#f6f9fa}
h1,h2,h3{line-height:1.35}h2{margin-top:2em;color:#006860}div,pre{overflow:auto;background:white;border-radius:10px}
table{border-collapse:collapse;width:100%;font:14px/1.5 system-ui;font-variant-numeric:tabular-nums}
td,th{text-align:right;white-space:nowrap;padding:7px 10px;border-bottom:1px solid #dfebed}
th{background:#14384b;color:white}tr:nth-child(even){background:#ecf4f4}td:first-child{text-align:left}
pre{padding:1em;font-size:14px}summary{cursor:pointer;color:#03645f;padding:10px 0}
</style>""", f"<h1>{title}</h1>", intro, "<h2>怎样读表</h2>",
            "<p>同一组内每次只启动一个进程。先用基线跑 5 对，再将每个候选与基线交替顺序各跑 5 对。"
            "主表使用 P50，展开尾部耗时可查总耗时 P95。两列绝对值为各进程对应分位数的中位数，变化列为逐对相对差的中位数。"
            "至少 4 对同向且幅度严格超过同版绝对差的 P95 才标方向。首轮只描述，零基数不判方向。"
            "耗时为 ns，分配为 B，均以较小为优。线程列是候选实际参与数范围，样本数按每进程计。"
            "不同组之间不排名，分项有重叠时不能相加。展开可查每对变化与实测校验记录。</p>",
            f"<p>{escape(plan['config'])} · {escape(data['system'])} · 基准提交 {escape(data['base'][:10])}</p>"]
    for group, runs in zip(plan["groups"], data["runs"], strict=True):
        base = group["variants"][0]
        page.append(f"<h2>{escape(group['name'])} · 后台预算 {group['workers']} · 基线 {escape(base)}</h2>")
        overview, tails, stages, details = [], [], [], []
        for (case, n), v, m, checksum, workers, stat in compare(group, runs):
            delta = stat["change_pct"]["p50"]
            key = [case, n, v, m]
            row = key + [f"{workers[0]}–{workers[1]}", stat["a"]["count"] // 5,
                         *(f"{stat[s]['p50']:,.2f}" for s in ("a", "b")),
                         percent(delta["median"]), percent(delta["noise_p95"]), DECISIONS[delta["decision"]]]
            (overview if m in ("total_ns", "allocated_bytes") else stages).append(row)
            details.append(key + [checksum] + [percent(p["change_pct"]["p50"]) for p in stat["pairs"]])
            if m == "total_ns":
                if row[5] >= 20 and all(stat[s]["p95"] is not None for s in ("a", "b")):
                    tail = stat["change_pct"]["p95"]
                    tails.append(row[:6] + [*(f"{stat[s]['p95']:,.2f}" for s in ("a", "b")),
                                           percent(tail["median"]), percent(tail["noise_p95"]),
                                           DECISIONS[tail["decision"]]])
                    details.append(key[:3] + ["total_ns P95", checksum] +
                                   [percent(p["change_pct"]["p95"]) for p in stat["pairs"]])
                print(group["name"], *key, *row[-5:], flush=True)
        headers = ["输入", "规模", "候选", "指标", "线程", "样本", "基线", "候选", "变化", "噪声", "结果"]
        page.append(table(headers, overview))
        if tails:
            page.extend(["<details><summary>展开尾部耗时 P95</summary>", table(headers, tails), "</details>"])
        if stages:
            page.extend(["<details><summary>展开阶段成本</summary>", table(headers, stages), "</details>"])
        page.extend(["<details><summary>逐对变化与校验值</summary>",
                     table(headers[:4] + ["校验值", "1", "2", "3", "4", "5"], details), "</details>"])
        checks = {run[3]: [r["checks"] for r in run[4]] for run in runs}
        page.append("<details><summary>每种方法的最后一次自检</summary><pre>"
                    + escape(json.dumps(checks, ensure_ascii=False, indent=2)) + "</pre></details>")
    page.append("<details><summary>复测参数与输入 SHA-256</summary><pre>"
                + escape(json.dumps([plan, data["files"]], ensure_ascii=False, indent=2))
                + "</pre></details></html>")
    return "\n".join(page)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="evidence folder containing plan.json")
    parser.add_argument("--replay", action="store_true")
    args = parser.parse_args()
    path = args.directory
    plan = json.loads((path / "plan.json").read_text("utf8"))
    raw = path / "samples.json.gz"
    if args.replay:
        data = json.loads(gzip.decompress(raw.read_bytes()))
        require(data["plan"] == plan, "plan differs from captured data")
    else:
        data = collect(plan)
    intro = path / "intro.html"
    page = render(data, intro.read_text("utf8") if intro.exists() else "")
    if not args.replay:
        raw.write_bytes(gzip.compress(json.dumps(data, separators=(",", ":"), allow_nan=False).encode(), mtime=0))
    (path / "report.html").write_text(page, encoding="utf8")


if __name__ == "__main__":
    sys.exit(main())
