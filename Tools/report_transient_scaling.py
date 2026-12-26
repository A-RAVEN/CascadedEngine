"""Render the three offline-verified transient allocation studies as one Chinese HTML page."""
import argparse
import html
import hashlib
import json
import math
from collections import defaultdict
from pathlib import Path

from transient_interval_tables import build_tables


APIS = ("d3d12", "vulkan")
API = {"d3d12": "D3D12", "vulkan": "Vulkan"}
VERSIONS = ("old", "current")
VERSION = {"old": "旧版", "current": "本版"}
STAGES = {"buildNs": "建图", "submitNs": "提交返回", "waitNs": "等完成点", "readNs": "读回与校验"}
NATIVE = {"validate": "验证", "slot": "取得执行槽", "setup": "准备", "executor": "执行器总段",
          "compile": "图编译", "resources": "资源规划与准备", "record": "录制命令",
          "retire": "退休处理", "release": "释放", "dispatch": "原生提交", "queueWait": "发出队列等待",
          "batchWait": "等待批次", "slotWait": "等待执行槽", "contextWait": "等待上下文"}
KINDS = {"image": "仅附件", "sampled": "附件写入后采样", "stagger-image": "交替声明附件绘制",
         "sampled-stagger": "交替声明写入和采样", "transfer": "只上传", "buffer": "结构化缓冲与消费",
         "compute": "带常量的计算", "mixed": "交替大小", "mixed-grouped": "按大小分组",
         "frequency": "均匀更新", "frequency-hot": "热点更新", "live-together": "集中声明生产与消费",
         "lifetime": "逐件声明生产与消费", "burst": "突发→小图→再次突发", "queue": "跨图读前一结果",
         "queue-independent": "各图读独立输入", "texture": "纯附件原图", "cycle": "执行槽轮转"}


def esc(value):
    return html.escape(str(value), quote=True)


def number(value):
    if value is None:
        return "未观测"
    if isinstance(value, int):
        return f"{value:,}"
    return str(value)


def mib(value):
    if value is None:
        return "未观测"
    if value == 0:
        return "0 B"
    if 0 < value < 1024:
        return f"{value} B"
    if 0 < value < 2**20:
        return f"{value / 1024:,.2f} KiB"
    return f"{value / 2**20:,.2f} MiB"


def quantile(data, q=50):
    return sorted(data)[math.ceil(len(data) * q / 100) - 1] if data else None


def milliseconds(ns):
    return "—" if ns is None else f"{ns / 1e6:,.3f}"


def distribution(values):
    if not values:
        return "—"
    return f"{milliseconds(quantile(values))} / {milliseconds(quantile(values, 90))} ({len(values)})"


def table(headers, rows):
    head = "".join(f'<th scope="col">{esc(c)}</th>' for c in headers)
    body = "".join("<tr>" + "".join(f"<td>{esc(v)}</td>" for v in row) + "</tr>" for row in rows)
    return f'<div class="scroll" tabindex="0"><table><thead><tr>{head}</tr></thead><tbody>{body}</tbody></table></div>'


def fold(title, content, expanded=False):
    return f'<details{" open" if expanded else ""}><summary>{esc(title)}</summary>{content}</details>'


def section(key, title, blurb, content):
    return f'<section id="{key}"><h2>{esc(title)}</h2><p>{esc(blurb)}</p>{content}</section>'


def notes(txt):
    return f'<p class="note">{esc(txt)}</p>'


def read(file):
    return json.loads(file.read_text(encoding="utf-8-sig"))


class Study:
    def __init__(self, summary, plan):
        self.records = list(summary["results"].values())
        self.names = {}
        self.by = defaultdict(list)
        for entry in plan["attempts"]:
            case = entry["case"]
            self.names[case["name"]] = case
        for record in self.records:
            self.by[record["case"], record["api"], record["version"]].append(record)
        planned = {e["id"] for e in plan["attempts"]}
        if len(planned) != summary["processes"] or planned != set(summary["results"]):
            raise ValueError("matrix plan and summary process IDs differ")

    def graphs(self, name, api, version, detailed=False, cold=False, step=None):
        return [g for r in self.by[name, api, version] if (r["sweep"] == 2) == detailed
                for g in r["graphs"] if (g["rep"] == 0) == cold and (step is None or g["graph"] == step)]

    def values(self, name, api, version, field, **filters):
        return [g[field] for g in self.graphs(name, api, version, **filters) if g["ok"] and field in g]

    def obs(self, name, api, version, key, step=None):
        """Peak of recorded submitted snapshots, never aggregate simultaneous observations across runs."""
        rows = []
        for r in self.by[name, api, version]:
            if r["sweep"] != 2:
                continue
            for g in r["graphs"]:
                if g["ok"] and (step is None or g["graph"] == step):
                    snap = r["observations"][f"scaling.{g['rep']}.{g['graph']}.submitted"]
                    if snap.get(key) is not None:
                        rows.append(snap[key])
        return max(rows, default=None)

    def label(self, name):
        a = self.names[name]
        kind, size, count, h = (a[k] for k in ("kind", "size", "count", "height"))
        if kind in ("image", "sampled", "stagger-image", "sampled-stagger"):
            spec = f"{size}×{h}，{count} 张"
        elif kind in ("mixed", "mixed-grouped"):
            spec = f"{size} / {h} B，{count} 件"
        else:
            spec = f"{size:,} B × {count}"
        return f'{KINDS[kind]} · {spec}' + ("（换名）" if a.get("rename") else "")


def texture_section(s):
    rows = []
    for kind in ("image", "sampled"):
        for n in (1, 4, 5, 8, 9, 0):
            side, count = (2048, n) if n else (6144, 1)
            name = f"{kind}-{side}x{count}"
            row = [s.label(name), mib(side**2 * count * 16)]
            for api in APIS:
                for version in VERSIONS:
                    vals = s.values(name, api, version, "submitNs")
                    row.append(f'{mib(s.obs(name, api, version, "submittedCycleAliasBytes"))} · {milliseconds(quantile(vals))}'
                               if vals else "无成功计时")
            rows.append(row)
    description = ("每像素含四个 32 位浮点分量。一张 2,048×2,048 纹理的有效载荷为 64 MiB；"
                   "九张和一张 6,144×6,144 都有 576 MiB 像素数据。九张要录制更多命令，两图耗时差不能归因于分配策略。"
                   "每格先列该图提交时新推进的执行槽周期中别名物理字节的最大值，再列普通热图提交中位数（ms）。"
                   "此项只覆盖图内别名分配。活跃执行槽、图分配合计及外部结果另有范围，在完整矩阵中分列。")
    return section("textures", "大纹理从一张增加到九张时发生了什么？", description,
                   table(["输入", "像素有效载荷", "D3D12 旧版", "D3D12 本版", "Vulkan 旧版", "Vulkan 本版"], rows)
                   + notes("纯附件组验证真实录制、提交与完成。采样伴随组对每张图的 16×16 个输出逐字读回；"
                           "这些观测点覆盖清除、保存和再写入的区域，未逐个读回大纹理的所有像素。历史采样复跑沿用光栅绘制。"))


def small_section(s, tables):
    rows = []
    for name, case in s.names.items():
        if case["kind"] not in {"transfer", "compute"} and not name.startswith("boundary-"):
            continue
        row = [s.label(name)]
        for api in APIS:
            for version in VERSIONS:
                peak = s.obs(name, api, version, "submittedCycleAliasBytes")
                vals = s.values(name, api, version, "submitNs")
                row.append(f"{mib(peak)} · {milliseconds(quantile(vals))}" if vals else "无成功计时")
        rows.append(row)
    control = []
    for r in tables["packing"]["rows"]:
        if r["step"] == 0:
            control.append([r["case"], r["mode"], mib(r["target"]), mib(r["graphBytes"]),
                            mib(r["padding"]), mib(r["tail"]), number(r["copies"]), number(r["waits"])])
    return section("buffers", "小缓冲与常量分别花在哪里？",
                   "同总量单块与多块都上传相同的逻辑字节流，申请数和复制命令数随分块改变。每格为图内别名物理峰值及普通热图提交中位数（ms）。"
                   "65,532、65,536、65,540 B 测的是结构化缓冲和传输边界，着色常量由独立的计算及常量放置组测量。",
                   table(["输入", "D3D12 旧版", "D3D12 本版", "Vulkan 旧版", "Vulkan 本版"], rows)
                   + '<h3>在同一张图上切换 D3D12 放置策略</h3>'
                   + table(["负载定位", "放置", "目标页", "图内物理", "对齐填充", "页尾余量", "复制数", "等待数"], control)
                   + notes("切换放置方式的对照保留相同数据与命令。目标页只含指定缓冲或常量，整图物理量还含其他图内资源。"
                           "Vulkan 依实际绑定区分同池、独立和外部资源，详细路径见区间重放。"))


def costs_section(s, tables):
    rows = []
    for name in s.names:
        if not name.startswith("burst-"):
            continue
        for i, phase in enumerate(("首次突发", "回落到小图", "再次突发")):
            row = [s.label(name), phase]
            for api in APIS:
                for version in VERSIONS:
                    vals = s.values(name, api, version, "submitNs", step=i)
                    cap = s.obs(name, api, version, "stagingCapacity", step=i)
                    row.append(f"{mib(cap)} · {milliseconds(quantile(vals))}" if vals else "无成功计时")
            rows.append(row)
    decisions = defaultdict(list)
    for r in tables["cache"]["rows"]:
        decisions[r["case"]].append(r)
    caches = []
    for name, group in decisions.items():
        caches.append([name, mib(sum(r["trimmed"] for r in group)), mib(sum(r["createdAfterTrim"] for r in group)),
                       mib(max(r["retained"] for r in group)), mib(max(r["temporary"] for r in group)),
                       sum(r["retire"] is not None for r in group)])
    interpretation = []
    for api in APIS:
        normal = decisions.get(f"cache/{api}-natural")
        pressure = decisions.get(f"cache/{api}-pressure")
        if normal and pressure:
            natural_trim = sum(r["trimmed"] for r in normal)
            clipped = sum(r["trimmed"] for r in pressure)
            rebuilt = sum(r["createdAfterTrim"] for r in pressure)
            interpretation.append(f"{API[api]} 自然预算轨迹累计裁剪 {mib(natural_trim)}，受控压力下裁剪 {mib(clipped)}，"
                                  f"随后又新建 {mib(rebuilt)} 常驻页。")
    return section("uploads", "上传突发过后，显存何时归还？",
                   "每一轮保持相同的三步顺序。80 MiB 单笔超过原 64 MiB 页；四笔 20 MiB 虽然总量相等，上传请求与计算分派仍有差异。"
                   "每格为成功提交时各槽暂存容量之和的最高观测值（含临时分配），以及该步普通热轮提交中位数（ms）。",
                   table(["突发输入", "步骤", "D3D12 旧版", "D3D12 本版", "Vulkan 旧版", "Vulkan 本版"], rows)
                   + '<h3>按维护事件对账</h3>' + "<p>" + esc(" ".join(interpretation)) + "</p>"
                   + table(["运行", "累计裁剪", "裁剪后累计新建", "保留容量峰值", "临时容量峰值", "有退休记录的步数"], caches)
                   + notes("natural 使用自然预算，pressure 为受控预算，gate 刻意延迟完成。完成点就绪后，后续退休或维护事件才能把页归还；"
                           "累计新建列包含发生裁剪后的所有新页。逐步的提交和等待时间见维护表。"))


def compare_section(s, tables, paired):
    rows = []
    for api in APIS:
        for name, outcome in sorted(paired.items()):
            if not name.startswith(api + "-") or "waitCountDifference" not in outcome:
                continue
            rows.append([API[api], name, str(outcome["waitCountDifference"]), "未观测"])
    holes = []
    for api in APIS:
        relevant = [r for r in tables["constraints"]["rows"] if f"/{api}-" in r["case"]]
        holes.append([API[api], len(relevant), sum(r["within"] for r in relevant), sum(r["fragmentedGrowth"] for r in relevant),
                      sum(r["across"] for r in relevant), sum(r["align"] for r in relevant),
                      sum(r["short"] for r in relevant)] if relevant else [API[api], 0, *["未观测"] * 5])
    paired_rows = []
    for name, outcome in paired.items():
        for case, d in outcome.items():
            if not isinstance(d, dict) or "graphBlocks" not in d:
                continue
            blocks = list(d["graphBlocks"].values())
            paired_rows.append([name, case, mib(max((r["virtualBytes"] for r in blocks), default=None)),
                                mib(max((r["committedBytes"] for r in blocks), default=None)),
                                mib(d["maxInteriorHoleBytes"]), number(d.get("waitsOrderingRead"))])
    return section("sync", "空洞是否迫使增块，共页是否多等了一次？",
                   "用请求时刻、兼容组、绝对起点及对齐要求重放空闲区间。仅当同一可兼容块内空闲总量足够而各连续段都太短，才能判定块内外部碎片。"
                   "下表按有区间轨迹的组汇总请求次数，重试及受控故障仍保留在对应运行中。",
                   table(["后端", "轨迹组", "块内碎片", "因此增块", "余量跨块", "受对齐限制", "兼容组总余量不足"], holes)
                   + '<h3>别名交接相对同工作量独立布局的队列等待</h3>'
                   + table(["后端", "实际布局", "等待次数差（次）", "GPU 停顿"], rows)
                   + notes("同一物理队列可用命令顺序或屏障完成交接。跨队列读边需检查生产者完成点、实际队列等待和目标阶段。"
                           "等待次数差包括必要同步；CPU 等完成点的时间还包含调度与主机开销。")
                   + notes("原七张非方纹理组及十九个缓冲组只改变声明的先后。实际编译合批后，配对组的资源寿命区间相同。"
                           "这些轨迹可以检验声明顺序的作用，实际错峰的效应需查看独立的依赖链对照。")
                   + fold("展开声明顺序、更新和队列对照",
                          table(["对照", "输入", "每图虚拟块峰值", "每图已提交物理块峰值", "内部空闲最大值", "为读边建立顺序的等待"],
                                paired_rows)))


def tradeoffs(s):
    rows = []
    comparisons = []
    for name in s.names:
        for api in APIS:
            steps = sorted({g["graph"] for r in s.by[name, api, "current"] for g in r["graphs"]})
            for step in steps:
                old, cur = [s.values(name, api, v, "submitNs", step=step) for v in VERSIONS]
                if old and cur:
                    comparisons.append((quantile(cur) - quantile(old), name, api, step, quantile(old), quantile(cur)))
    for delta, name, api, step, old, cur in sorted((r for r in comparisons if r[0] > 0), reverse=True)[:6]:
        rows.append([s.label(name), API[api], step, milliseconds(old), milliseconds(cur), milliseconds(delta)])
    larger = sum(d[0] > 0 for d in comparisons)
    explanation = (f"在旧版和本版都成功的 {len(comparisons)} 个「输入、后端、步进」组合中，"
                   f"{larger} 个组合的本版普通热轮提交中位数较高。表中按增加的毫秒数列出最大六项。"
                   "这是本机两遍轮换的观测差值，不能据此断定各项差异都可稳定复现或都由分配器造成。")
    return section("tradeoffs", "哪些输入付出了更多提交时间？", explanation,
                   table(["负载", "后端", "步进", "旧版 ms", "本版 ms", "增加 ms"], rows)
                   + notes("排查顺序可以从增加毫秒数最大的输入开始，先对照相同输入的原生资源准备、录制和退休阶段，"
                           "再用真实绑定及空闲区间定位增块原因；验证裁剪策略时同时观察再次突发的重建容量和时间。"))


def mirror_costs(s, root, detail):
    from transient_scaling_check import clock_fields, records

    results = {}
    # Only mirrored tasks from the verified detail suite share these native
    # operations. The historical, packing and gated suites have other inputs.
    for path in sorted(detail["cases"]):
        if not path.startswith("mirror/"):
            continue
        api, name = path.split("/")[1].split("-", 1)
        log = (root / path / "test_output" / "TestTransientScaling.log").read_text(encoding="utf8", errors="replace")
        all_records = records(log, "[F-AUDIT] ")
        rows = [r for r in all_records if r["tag"] == "graph"]
        ref = s.by[name, api, "current"]
        fields = ("rep", "graph", "ok", "uploadBytes", "draws", "dispatches", "stages", "words", "sum", "weighted", "streamHash")
        actual = [tuple(g[k] for k in fields) for g in rows]
        if len(ref) != 3 or any(actual != [tuple(g[k] for k in fields) for g in run["graphs"]] for run in ref):
            raise ValueError(f"mirror work/output differs from paired matrix: {path}")
        for r in rows:
            clock_fields(r)
        results[path] = [{k: r[k] for k in (*fields, *STAGES)} for r in rows]
    return results


def observation_section(s, mirrored, process_times):
    rows = []
    process_rows = []
    for path, obs in mirrored.items():
        api, name = path.split("/")[1].split("-", 1)
        runs = s.by[name, api, "current"]
        state = [[r["processNs"] for r in runs if (r["sweep"] == 2) == on] for on in (False, True)]
        process_rows.append([s.label(name), API[api], *(distribution(v) for v in state),
                             distribution([process_times[path]])])
        for step in sorted({g["graph"] for g in obs}):
            sets = [s.graphs(name, api, "current", detailed=on, step=step) for on in (False, True)]
            sets.append([g for g in obs if g["rep"] > 0 and g["graph"] == step])
            for key, title in STAGES.items():
                rows.append([s.label(name), API[api], step, title, *(distribution([g[key] for g in group if g["ok"]]) for group in sets)])
    witnesses = []
    for name in ("queue", "queue-independent"):
        for api in APIS:
            for v in VERSIONS:
                groups = []
                for on in (False, True):
                    values = [g["witnessNs"] for g in s.graphs(name, api, v, detailed=on, step=3)
                              if g["ok"] and "witnessNs" in g]
                    groups.append(distribution(values))
                witnesses.append([s.label(name), API[api], VERSION[v], *groups])
    return section("observations", "观测本身增加了多少成本？",
                   "同一输入、后端、轮次与图序分别校对上传字节、绘制、分派、图阶段和读回字。"
                   "以下三种配置均为本版的独立进程。完整事件采集还包含专门构建、写轨迹和环境负载；部分采集与另一个版本的 CPU 编译时段重叠。"
                   "差值衡量整个配置，无法拆出单个探针的净成本。数值为热轮 p50 / p90（n），单位 ms。",
                   fold("展开三种配置的建图、提交、等待和读回耗时", table(
                       ["输入", "后端", "步进", "阶段", "普通", "统计及 CPU 阶段", "完整 GS 事件配置"], rows))
                   + fold("展开整次进程的成本，含启动、取样和轨迹输出",
                          notes("每个进程包含一次首次和三次热轮。这里按运行收据计开始至结束的总墙钟时间，包含四段逐图计时以外的成本。"
                                "单进程组只有一个实测值，不能单独估计波动。")
                          + table(["输入", "后端", "普通 ms", "统计及 CPU 阶段 ms", "完整 GS 事件配置 ms"], process_rows))
                   + '<h3>四图完成后的内容验证</h3>'
                   + table(["输入", "后端", "版本", "普通镜像 ms", "统计配置镜像 ms"], witnesses)
                   + notes("四张工作图各自提交，全部提交后才等其完成。验证时另发一张 Direct 图，把四个结果映射到可读输出。"
                           "镜像时间每轮只在最后一个步进记一次，原四图的提交和等待分布不含此项。"))


def history_section(history):
    by_case = defaultdict(dict)
    for r in history:
        by_case[r["api"], r["kind"], r["size"], r["count"]][r["version"]] = r
    rows = []
    for (api, kind, size, count), versions in by_case.items():
        def outcome(row):
            f = row["failure"]
            return (f"提交前失败，状态 {f['status']}，错误 {f['error']}" if f else
                    f"完成 {row['complete']} / {row['graphs']} 图")
        old, cur = (versions[v] for v in VERSIONS)
        origin = old["original"]
        rows.append([API[api], KINDS[kind], size, count, origin["location"],
                     origin["adapter"][-1] if origin["adapter"] else "原件无 LUID",
                     "拒绝" if old["originalRefused"] else "曾执行", outcome(old), outcome(cur),
                     old["rasterPixels"], cur["rasterPixels"]])
    originals = sum(next(iter(rs.values()))["originalRefused"] for rs in by_case.values())
    failed = [sum(bool(r["failure"]) for r in history if r["version"] == v) for v in VERSIONS]
    return section("history", "最初无法提交的输入，这次能否执行？",
                   f"最初记录有 {len(by_case)} 个后端与输入组合，其中 {originals} 个曾在提交前失败。"
                   f"本次使用原形状逐项重放两版，共 {len(history)} 个进程；旧版观察到 {failed[0]} 个失败，本版 {failed[1]} 个。"
                   "曾失败与本次失败分别填列。历史光栅伴随组核对的是本次重放时 32×32 最终外部附件的全部像素。"
                   "计算采样矩阵读取每个源纹理的 16×16 个点，二者的消费动作和证据范围不同。",
                   fold("展开历史原形状与复跑处置", table(["后端", "原负载", "尺寸（像素或 B）", "数量", "原件位置",
                                                         "原件 GPU LUID", "历史结果", "本次旧版", "本次本版",
                                                         "旧版核对的光栅像素", "本版核对的光栅像素"], rows)))


def case_details(s, name):
    runs = sorted((r for api in APIS for v in VERSIONS for r in s.by[name, api, v]), key=lambda a: a["id"])
    aggregate, show_native, budget, snapshots, raw = [], [], [], [], []
    steps = sorted({g["graph"] for r in runs for g in r["graphs"]})
    for api in APIS:
        for v in VERSIONS:
            for on in (False, True):
                for cold in (True, False):
                    for step in steps:
                        graphs = s.graphs(name, api, v, detailed=on, cold=cold, step=step)
                        good = [g for g in graphs if g["ok"]]
                        stage = "首次" if cold else "热轮"
                        aggregate.append([API[api], VERSION[v], "统计" if on else "普通", stage, step,
                                          f"{len(good)} / {len(graphs)}",
                                          *(distribution([g[k] for g in good]) for k in STAGES)])
                        if on and good:
                            for key in sorted({k for g in good for k in g["native"]}):
                                show_native.append([API[api], VERSION[v], stage, step,
                                                    NATIVE.get(key, key), key,
                                                    distribution([g["native"][key] for g in good if key in g["native"]])])
    for r in runs:
        for phase, obs in r["observations"].items():
            snapshots.append([r["id"], phase, number(obs.get("cycleSequence")), *(mib(obs.get(k)) for k in ("submittedCycleAliasBytes", "activeSlotAliasBytes", "graphAllocated", "uploadAllocated",
                                                                         "stagingCapacity")), number(obs["measuredNs"])])
            for d in obs["budgets"]:
                budget.append([r["id"], phase, d["domain"], d["source"], mib(d.get("usage")),
                               mib(d.get("budget")), d.get("reason") or "—"])
        for g in r["graphs"]:
            raw.append([r["id"], g["rep"], g["graph"], g["status"], g["error"], g["queue"], g["submissions"],
                        g["uploadBytes"], g["draws"], g["dispatches"], g["words"], g["sum"], g["weighted"],
                        *(g[k] for k in STAGES), g.get("witnessNs", "—")])
    return (table(["后端", "版本", "配置", "阶段", "步进", "成功 / 尝试", *(t + " ms" for t in STAGES.values())], aggregate)
            + fold("原生 CPU 阶段与采样边界", notes("同名区间在一次提交内求并集。执行器总段包含图编译、资源准备和录制等子段，不同名称不能直接求和。")
                   + table(["后端", "版本", "阶段", "步进", "观测段", "原始名称", "p50 / p90 (n) ms"], show_native))
            + fold("每个阶段的分配、暂存及查询开销", table(
                ["进程", "阶段", "新提交周期", "该次提交的别名物理量", "仍活跃槽的别名物理量", "图分配合计", "上传分配合计", "跨槽暂存容量", "取样 ns"], snapshots))
            + fold("驱动域的预算与用量", table(["进程", "阶段", "域", "来源", "驱动用量", "预算", "状态说明"], budget))
            + fold("每次尝试的工作量、返回状态和原始时间", notes("rep=0 为首次。状态 3 为成功，2 为拒绝，5 为失败。"
                   "队列掩码按 Direct=1、Compute=2、Copy=4 相加。两个和分别为逐字和与按位置加权和。")
                   + table(["进程", "rep", "图", "状态", "错误", "队列掩码", "提交次数", "上传 B", "绘制", "分派",
                            "校验字数", "和", "加权和", *(v + " ns" for v in STAGES.values()), "镜像 ns"], raw)))


def ledger(s):
    parts = []
    for name in s.names:
        parts.append(f'<article class="case" data-label="{esc(name + " " + s.label(name))}">'
                     + fold(s.label(name) + "　" + name, case_details(s, name)) + '</article>')
    search = ('<label for="search">筛选负载</label><input id="search" type="search" '
              'placeholder="输入尺寸、用途或运行名，例如 2048 或 queue"><output id="matches" aria-live="polite"></output>')
    return section("matrix", "查看每个输入的完整分布", f"共 {len(s.names)} 个输入。普通 AB 和 BA 两遍合并相同版本、后端、步进和冷热条件。"
                   "每个进程 1 轮首次、3 轮热运行。每格为成功样本的 p50 / p90（n），毫秒，nearest-rank 取排序后第 ⌈pn⌉ 项。"
                   "拒绝留在尝试分母，不进入成功耗时。逐图区域列出所有尝试，包括拒绝时返回所花的时间。",
                   search + "".join(parts))


def evidence_tables(data):
    parts = []
    for t in data["tables"]:
        cols = t["columns"]
        headers = [c["label"] + (f"（{c['unit']}）" if c["unit"] else "") for c in cols]
        rows = [[number(r.get(c["key"])) for c in cols] for r in t["rows"]]
        parts.append(fold(f"{t['title']}　{len(rows)} 行", notes(t["note"]) + table(headers, rows)))
    if data["issues"]:
        parts.append(table(["未核验位置", "原因"], [(r["path"], r["reason"]) for r in data["issues"]]))
    return section("intervals", "从申请区间查到实际物理块", "按申请时刻还原块内空闲段，再连到真实绑定、屏障、队列等待与退休事件。"
                   "各列只描述标明的范围。空表表示对应入口没有这样的记录，缺失观测以「未观测」列示。", "".join(parts))


def lifetime_section(study):
    """Show the physical experiment independently of the original declaration-order controls."""
    runs = list(study["results"].values())
    by_shape = defaultdict(list)
    for r in runs:
        by_shape[r["kind"], r["width"], r["height"], r["count"]].append(r)
    cases = []
    physical_summary = []
    for (kind, width, height, count), group in by_shape.items():
        shape = (f"{width}×{height} RGBA32F 纹理 × {count}" if kind == "image"
                 else f"{width * height * 4:,} B 结构化缓冲 × {count}")
        time_rows, samples, placements, objects = [], [], [], []
        for api in APIS:
            for order, label in (("overlap", "并存"), ("chain", "依次消费")):
                subset = [r for r in group if r["api"] == api and r["order"] == order]
                traced, = [r for r in subset if r["physical"] is not None]
                physical = traced["physical"]["repetitions"]
                for run in subset:
                    for g in run["graphs"]:
                        samples.append([run["id"], g["rep"], g["status"], g["error"], g["submissions"],
                                        g["draws"], g["dispatches"], g["uploadBytes"], g["checkedWords"], g["token"],
                                        g["sum"], g["weighted"], *(number(g[k]) for k in STAGES)])
                for version, config, choose in (
                    ("old", "普通", (0, 1)), ("current", "普通", (0, 1)),
                    ("old", "统计及 CPU 阶段", (2,)), ("current", "统计及 CPU 阶段", (2,)),
                    ("probe", "完整 GS 轨迹", (3,)),
                ):
                    member = [r for r in subset if r["version"] == version and r["sweep"] in choose]
                    for cold in (True, False):
                        all_graphs = [g for r in member for g in r["graphs"] if (g["rep"] == 0) == cold]
                        good = [g for g in all_graphs if g["ok"]]
                        time_rows.append([API[api], label, VERSION.get(version, "本版"), config,
                                          "首次" if cold else "热轮", f"{len(good)} / {len(all_graphs)}",
                                          *(distribution([g[k] for g in good]) for k in STAGES)])
                for p in physical:
                    graph = p["graph"]
                    placements.append([API[api], label, p["rep"], graph, number(p["peakLiveObjects"]),
                                       number(p["reusedPairCount"]), number(p["distinctReusedIntervals"]),
                                       *(mib(p[k]) for k in ("peakLivePayloadBytes", "peakLiveRangeBytes",
                                                             "peakLiveNativeAllocationBytes", "graphPeakLiveRequirementBytes",
                                                             "graphVirtualBackingBytes", "graphNativeBackingBytes",
                                                             "graphNonvirtualResourceRequirements"))])
                    for o in p["objects"]:
                        objects.append([API[api], label, p["rep"], graph, o["id"], o["first"], o["last"],
                                        o["produce"]["event"], o["consume"]["event"], o["heap"], o["start"], o["end"],
                                        o["allocationStart"], o["allocationBytes"], o["alignment"]])
                def observed(field, fmt=number):
                    vals = [p[field] for p in physical]
                    if not vals or any(v is None for v in vals):
                        return "未观测"
                    lo, hi = min(vals), max(vals)
                    return fmt(lo) if lo == hi else f"{fmt(lo)} 至 {fmt(hi)}"
                physical_summary.append([shape, API[api], label, len(physical), observed("peakLiveObjects"),
                                         observed("peakLivePayloadBytes", mib), observed("peakLiveNativeAllocationBytes", mib),
                                         observed("graphNativeBackingBytes", mib), observed("distinctReusedIntervals")])
        cases.append(fold(shape, table(["后端", "顺序", "版本", "观测", "阶段", "成功 / 尝试",
                                        *(title + " ms" for title in STAGES.values())], time_rows)
                     + fold("逐图物理计量", table(["后端", "顺序", "轮次", "原生图", "存活对象峰值", "共用区间的对象对",
                                                 "不同复用区间", "活跃有效载荷峰值", "活跃保留区间峰值", "活跃原生分配峰值",
                                                 "全图同时活跃需求峰值", "虚拟放置路径的物理后备", "全图物理后备",
                                                 "其他路径的资源需求"], placements))
                     + fold("实际资源的生产、消费与物理放置", notes("首次和末次是包含两端的批次序号。堆身份只在当次进程和图内可比，"
                            "起点包含首字节，终点指向区间之后的首字节。")
                            + table(["后端", "顺序", "轮次", "原生图", "对象", "首次", "末次", "生产事件", "消费事件",
                                     "堆", "起点 B", "终点 B", "底层分配起点 B", "分配量 B", "对齐 B"], objects))
                     + fold("全部图与读回凭据", table(["运行", "轮次", "状态", "错误", "提交次数", "绘制",
                                                     "分派", "上传 B", "核对字数", "最终 token", "和", "加权和",
                                                     *(v + " ns" for v in STAGES.values())], samples))))
    failed = sum(not g["ok"] for r in runs for g in r["graphs"])
    total = sum(len(r["graphs"]) for r in runs)
    return section("lifetimes", "真正缩短寿命，可以收回多少空间？",
                   f"补充实验完成 {study['completed']} / {study['planned']} 个独立进程，"
                   f"逐图保留 {total} 次尝试，其中 {failed} 次未成功。两种顺序执行相同的生产、消费、上传和完整输出校验。"
                   "每个生产操作读取一个外部 GPU 值，每个消费操作读回局部资源并更新该值；由实际命令、读写对象和批次确认生存区间。",
                   table(["输入", "后端", "顺序", "物理轨迹图数", "存活数峰值", "目标有效载荷峰值",
                          "活跃底层分配峰值", "全图物理后备", "不同复用区间"], physical_summary)
                   + notes("表中数值为四张实测图各自计算的峰值，若结果不同则列出范围。底层分配按堆、偏移和长度去重，"
                           "共享同一分配的多个缓冲切片只计一次。全图物理后备还包含非目标对象；存在无法精确核对的独立分配时留作未观测。"
                           "每种长度分开比较普通运行的 CPU 时间和完整轨迹的物理结果。")
                   + "".join(cases))


def leads(s, tables, paired):
    answers = []
    for api in APIS:
        solo = s.obs("image-2048x1", api, "current", "submittedCycleAliasBytes")
        nine = s.obs("image-2048x9", api, "current", "submittedCycleAliasBytes")
        tiny = s.obs("copy-80x1000", api, "current", "submittedCycleAliasBytes")
        old_tiny = s.obs("copy-80x1000", api, "old", "submittedCycleAliasBytes")
        single = s.obs("copy-80000x1", api, "current", "submittedCycleAliasBytes")
        layout = paired.get(api + "-natural", {}).get("waitCountDifference")
        t0, t1 = (quantile(s.values("copy-80x1000", api, v, "submitNs")) for v in VERSIONS)
        answers.append(f'<div><h3>{API[api]}</h3><p>本版纯附件从一张 2K 纹理增至九张，'
                       f'新提交图的别名分配峰值由 <b>{mib(solo)}</b> 变为 <b>{mib(nine)}</b>。'
                       f'上传同样的 80,000 B，本版分成一千件时占 {mib(tiny)}，单块占 {mib(single)}。'
                       f'同一份千件输入在旧版占 {mib(old_tiny)}；普通热轮提交中位数从 {milliseconds(t0)} ms 变为 {milliseconds(t1)} ms。</p>'
                       f'<p>等工作量的别名交接实验中，自然布局相对独立布局的队列等待次数差为 <b>{number(layout)}</b>。'
                       '具体读边及屏障见同步表。</p></div>')
    pack = {r["case"]: r for r in tables["packing"]["rows"] if r["step"] == 0}
    if all(f"constants/{k}-{p}" in pack for k in ("dense", "full") for p in ("packed", "exclusive")):
        def target(k, p):
            return mib(pack[f"constants/{k}-{p}"]["target"])
        answers.append('<div><h3>常量的收益取决于是否能共页</h3><p>'
                       f'D3D12 密集常量首轮的目标页从独占的 {target("dense","exclusive")} 变为打包的 {target("dense","packed")}。'
                       f'满页输入的两种策略分别为 {target("full","exclusive")} 和 {target("full","packed")}。'
                       '该对照保留了复制、绑定和 GPU 输出。</p></div>')
    return '<div class="leads">' + "".join(answers) + '</div>'


def decisions(s, tables, paired, life, adapter):
    packing = {r["case"]: r for r in tables["packing"]["rows"] if r["step"] == 0}
    life_rows = [r for r in life["results"].values() if r["physical"]]
    texture = next(r for r in life_rows if r["kind"] == "image" and r["width"] == 2048)
    buffer = next(r for r in life_rows if r["kind"] == "buffer")

    def peak(api, kind, width, order, field):
        run, = [r for r in life_rows if (r["api"], r["kind"], r["width"], r["order"]) == (api, kind, width, order)]
        return max(p[field] for p in run["physical"]["repetitions"])

    def med(case, api, version):
        return milliseconds(quantile(s.values(case, api, version, "submitNs", step=0)))

    def item(name, action, support, boundary, link):
        return (f'<article class="decision"><h3>{esc(name)}</h3><p><strong>{esc(action)}</strong></p>'
                f'<p>{esc(support)}</p><p class="note">{esc(boundary)} <a href="#{link}">查看实测对照</a></p></article>')

    spike = "sampled-2048x8"
    tex_stats = "；".join(f'{API[api]} 由 {mib(peak(api,"image",2048,"overlap","peakLiveNativeAllocationBytes"))} '
                         f'降至 {mib(peak(api,"image",2048,"chain","peakLiveNativeAllocationBytes"))}' for api in APIS)
    x, y = (packing[f"buffers/mixed-{k}"] for k in ("exclusive", "packed"))
    writable = [mib(peak("d3d12", "buffer", 63, order, "graphNativeBackingBytes")) for order in ("overlap", "chain")]
    dense, full = [[packing[f"constants/{family}-{k}"] for k in ("exclusive", "packed")] for family in ("dense", "full")]
    burst = "burst-20971520x4"
    burst_input = s.names[burst]
    stage = [s.obs(burst, "d3d12", v, "stagingCapacity", step=0) for v in VERSIONS]
    retire, gate = [], []
    for api in APIS:
        pressure = [r for r in tables["cache"]["rows"] if r["case"] == f"cache/{api}-pressure"]
        retire.append(f'{API[api]} 裁剪 {mib(sum(r["trimmed"] for r in pressure))}，'
                      f'随后新建 {mib(sum(r["createdAfterTrim"] for r in pressure))}')
        held = [r for r in tables["protected"]["rows"] if r["case"] == f"cache/{api}-gate"]
        gate.append(f'{API[api]} {mib(max(r["temporaryBytes"] for r in held))}')
    waits = "；".join(f'{API[api]} 的自然布局多 {paired[api+"-natural"]["waitCountDifference"]} 次，'
                      f'指定布局多 {paired[api+"-directed"]["waitCountDifference"]} 次' for api in APIS)
    content = (
        item("纹理块", "保留按兼容组增块和复用。能提前消费的附件，先缩短实际 GPU 寿命。",
             f"{texture['count']} 张 {texture['width']}×{texture['height']} RGBA32F 纹理由全部并存改为逐张消费后，目标资源同时活跃的底层分配峰值下降。{tex_stats}。"
             f"旧夹具只交换 {s.names['stagger-image-odd']['count']} 张非方纹理的声明顺序，两端编译后寿命相同。",
             f"容量收益不能保证提交更快。D3D12 的 {s.names[spike]['count']} 张 2K 采样伴随图，普通热轮提交中位数由 {med(spike,'d3d12','old')} "
             f"升至 {med(spike,'d3d12','current')} ms。调整块大小前，应核对同一兼容块中最大的对齐可放区间及实际增块原因。", "lifetimes")
        + item("D3D12 图内缓冲", "保留兼容小缓冲共页。对大量可写缓冲，先验证能否提前消费，再决定是否扩大共页范围。",
               f"相同混合缓冲图切换独占与打包，目标页由 {mib(x['target'])} 降至 {mib(y['target'])}，"
               f"两种策略均有 {y['copies']} 笔复制。另一张图的 {buffer['count']} 个可写缓冲各有 {buffer['width']*buffer['height']*4} B，有效载荷合计 "
               f"{mib(peak('d3d12','buffer',63,'overlap','peakLivePayloadBytes'))}；全部并存时整图物理后备为 {writable[0]}，"
               f"依次消费时为 {writable[1]}。",
               "扩展可写资源的共页能力，需要在同一输入下重核每个写入范围、读者完成点和屏障。整图数字还包含着色常量等其他对象。", "buffers")
        + item("着色常量", "保留小常量切片打包和满页路径，按绑定范围处理页边界。",
               f"D3D12 密集组首轮的目标页从 {mib(dense[0]['target'])} 降至 {mib(dense[1]['target'])}；"
               f"满页组的独占、打包分别为 {mib(full[0]['target'])}、{mib(full[1]['target'])}，两者均执行 {full[1]['copies']} 笔复制。",
               "目标页容纳不下整个有效绑定时，保留合法的独立放置。64 KiB 两侧的结构化缓冲用例验证传输与绑定边界，"
               "不能作为放宽常量缓冲视图上限的依据。", "buffers")
        + item("上传页", "保留普通请求复用页及超页临时分配。调整常驻页容量时，同时看物理占用和提交耗时。",
               f"D3D12 每图 {burst_input['count']} 笔 {mib(burst_input['size'])} 的首次突发步，旧版与本版的跨槽暂存容量峰值从 {mib(stage[0])} 降至 {mib(stage[1])}，"
               f"同一步普通热轮提交中位数由 {med(burst,'d3d12','old')} 升至 {med(burst,'d3d12','current')} ms。"
               f"Vulkan 在单笔 80 MiB 输入的本版暂存容量峰值为 {mib(s.obs('burst-83886080x1','vulkan','current','stagingCapacity',step=0))}。",
               "单笔 80 MiB 与四笔 20 MiB 的命令数和分派不同。复核阈值时固定每笔长度、数量和更新顺序，检查真实临时分配是否在完成后释放。", "uploads")
        + item("退休、预算和再次增长", "保留完成点保护。优先调整受压后又迅速增长的常驻页，不宜因首次回落就立即清空缓存。",
               "受控压力轨迹中，" + "；".join(retire) + "。门控实验在旧图完成点仍未满足时观测到受保护的临时上传容量，"
               + "，".join(gate) + "。",
               "这些新建容量覆盖同一条轨迹此前裁剪后的所有维护步。调整裁剪节奏须同时检查回升时的重建量和等待时间；"
               "自然预算轨迹与受控压力分别报告。", "uploads")
        + item("跨队列和别名交接", "保留真实读写依赖与重叠区间的交接。优先调查新增等待里哪些可由既有队列顺序覆盖。",
               "同工作量的汇合图以独立放置为对照，" + waits + "。"
               "先核对产生和消费命令是否落在同一物理队列，再检查完成点、别名屏障及已退休证据。",
               "这里只测到等待次数和主机等待完成点的时间。GPU 队列实际停顿时长未测；在删除或合并任一等待前，需要具体依赖边的证明。", "sync")
    )
    return section("decisions", "按资源类型决定保留、调整或补证",
                   f"以下建议适用于本机 GPU（厂商 0x{adapter[0]:04x}，设备 0x{adapter[1]:04x}）及表列负载。"
                   "其他适配器、驱动预算、并发深度或资源用途会改变分配与同步成本，不能直接沿用这里的阈值或时间差。",
                   '<div class="decisions">' + content + '</div>')


STYLE = """
:root{color-scheme:light;--ink:#132d34;--muted:#4c646b;--accent:#086b66;--line:#c5d5d3;--paper:#f7faf9}
*{box-sizing:border-box}html{scroll-padding-top:1.2rem}body{margin:0;background:var(--paper);color:var(--ink);
font:16px/1.66 "Segoe UI","Microsoft YaHei",system-ui,sans-serif}header{background:#123638;color:#fff;padding:3.6rem max(4vw,calc((100vw - 1210px)/2)) 2.6rem}
main,nav{max-width:1280px;margin:auto;padding:0 2rem}nav{display:flex;gap:.5rem 1.25rem;flex-wrap:wrap;padding-top:1rem;padding-bottom:1rem}
nav a,a{color:var(--accent);text-underline-offset:.23em}header small{color:#a1d8ce;letter-spacing:.08em}h1{font-size:clamp(2rem,4vw,3.65rem);line-height:1.16;margin:.55rem 0 .9rem}
header p{max-width:80ch;margin:0;color:#dbecea}h2{font-size:clamp(1.45rem,2.5vw,2.05rem);line-height:1.32;margin:0 0 .8rem}h3{font-size:1.08rem;margin:1.35rem 0 .65rem}
section{padding:2rem 0;border-top:1px solid var(--line)}section>p{max-width:94ch;margin:.55rem 0 1.15rem}.note{font-size:.94rem;color:var(--muted)}
.leads{display:grid;grid-template-columns:repeat(auto-fit,minmax(238px,1fr));gap:1.4rem}.leads>div{border-left:3px solid #85b5a7;padding:0 1rem}.leads h3{margin:0}.leads p{margin:.45rem 0}
.decisions{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,340px),1fr));gap:1rem}.decision{background:#fff;border:1px solid var(--line);padding:.9rem 1.1rem}.decision h3{color:var(--accent);margin:0}.decision p{margin:.45rem 0}
.scroll{max-width:100%;overflow:auto;max-height:70vh;margin:.8rem 0;border:1px solid var(--line);background:#fff}table{border-collapse:separate;border-spacing:0;width:100%;font-size:.87rem;line-height:1.45;font-variant-numeric:tabular-nums}
th,td{text-align:left;padding:.5rem .7rem;border-bottom:1px solid #dae5e2;white-space:nowrap}th{color:#154944;background:#dfede8;position:sticky;top:0;z-index:1}tbody tr:nth-child(even){background:#f4f8f6}
details{border:1px solid var(--line);border-radius:.22rem;background:white;margin:.55rem 0;padding:.45rem .8rem}summary{cursor:pointer;font-weight:600;color:#165d58;padding:.2rem}summary:focus-visible,a:focus-visible,input:focus-visible{outline:3px solid #b45e10;outline-offset:2px}
input{font:inherit;padding:.4rem .7rem;max-width:100%;width:26rem;border:1px solid #829e98;border-radius:.22rem}label{display:block;font-weight:600}output{margin-left:.6rem;color:var(--muted)}
pre{white-space:pre-wrap;overflow-wrap:anywhere;font-size:.82rem;background:#e7f0ed;padding:1rem}.case[hidden]{display:none}footer{color:var(--muted);padding:1.5rem 0}
@media(max-width:700px){main,nav{padding-left:1rem;padding-right:1rem}header{padding:2.1rem 1rem}.scroll{max-height:60vh}}
@media print{header{background:#fff;color:#000;padding:0}header p,header small{color:#333}nav,input,label,output{display:none}.scroll{max-height:none;overflow:visible}main{padding:0}body{background:#fff;font-size:10pt}}
"""


def make_report(matrix_dir, history_dir, detail_dir, detail_summary, life_dir):
    matrix = read(matrix_dir / "summary.json")
    history = read(history_dir / "summary.json")
    detail = read(detail_summary)
    if detail["errors"] or not detail.get("operandSupplement"):
        raise ValueError("the reviewed supplemental native operand evidence is required")
    supplement = detail["operandSupplement"]
    lifetimes = read(life_dir / "summary.json")
    plan = read(matrix_dir / "plan.json")
    s = Study(matrix, plan)
    if len(history) != len(read(history_dir / "plan.json")) or detail["attempted"] != detail["planned"]:
        raise ValueError("run denominator differs from the frozen plan")
    adapter, = {tuple(r["adapter"]) for r in s.records}
    if {r["luid"] for r in history} != {adapter[2]}:
        raise ValueError("history and matrix run on different devices")
    life_plan = read(life_dir / "plan.json")
    if ({r["id"] for r in life_plan} != set(lifetimes["results"]) or
            lifetimes["completed"] != lifetimes["planned"] or lifetimes["planned"] != len(life_plan) or
            {r["adapter"] for r in lifetimes["results"].values()} != {adapter[2]}):
        raise ValueError("lifetime input inventory or adapter differs")
    tables = build_tables(detail)
    by_id = {t["id"]: t for t in tables["tables"]}
    mirror = mirror_costs(s, detail_dir, detail)
    process_times = {a["path"]: a["finishedNs"] - a["startedNs"] for a in read(detail_dir / "attempts.json")
                     if a["path"] in mirror}
    # Resolve the companion from its sealed contents after unpacking the evidence bundle.
    candidates = [seal.parent for seal in detail_dir.parent.glob("*/seal.json")
                  if hashlib.sha256(seal.read_bytes()).hexdigest() == supplement["sealSha256"]]
    if len(candidates) != 1:
        raise ValueError(f"expected one matching supplemental capture, found {len(candidates)}")
    extra_path = candidates[0]
    extra_name = extra_path.name
    sources = dict(matrix=matrix_dir.name, history=history_dir.name, detail=detail_dir.name,
                   detailSummary=detail_summary.name, operandSupplement=extra_name, life=life_dir.name)
    payload = dict(format=1, sources=sources, caseInputs=s.names, matrix=matrix, history=history,
                   detailTables=tables, paired=detail["paired"], mirrorCosts=mirror, mirrorProcessNs=process_times,
                   detailPlanned=detail["planned"], detailAttempted=detail["attempted"], lifetimes=lifetimes,
                   operandProcesses=supplement["processes"], operandSeal=supplement["sealSha256"],
                   originalDetailSeal=supplement["baseSealSha256"])
    embedded = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).replace("<", "\\u003c")
    n = sum(len(r["graphs"]) for r in s.records)
    failed = sum(r["failures"] for r in s.records)
    ordinary = sum(r["sweep"] < 2 for r in s.records)
    summary = (f"{len(s.names)} 种工作量在 D3D12、Vulkan 两个后端上逐项比较。"
               f"同一适配器的普通配置有 {ordinary} 个进程，开启统计及 CPU 阶段的配置有 {len(s.records)-ordinary} 个。"
               f"两者合计 {n} 次工作图尝试，保留 {failed} 次提交前失败，涉及 {matrix['failedProcesses']} 个进程。")
    intro = section("findings", "测量结果", summary, leads(s, by_id, detail["paired"]))
    detail_status = (f"详细轨迹实际尝试 {detail['attempted']} / {detail['planned']} 个进程。"
                     f"原记录中部分着色器操作数缺少原生绑定证据，另开 {supplement['processes']} 个同输入进程补验。"
                     "先核验原命令、输出与两次采集的工作量，再以补采时真正绑定的资源核对相应操作数。"
                     "原运行的缺口保留，补采进程与原进程分别计数。")
    scope = (f"适配器 vendor=0x{adapter[0]:04x}，device=0x{adapter[1]:04x}，LUID={adapter[2]}。"
             "旧版为 b488d716，本版为 103e9c39 对应实现，使用同一公共夹具及着色器。正式计时开始时两版均已构建。"
             "轮次 0 在新进程内首次建图，随后三轮输入和工作量固定。建图计时不含进程启动和着色器库准备。"
             + detail_status)
    commands = "\n".join(["$capture = 'out/gm10/f'", f'python Tools/audit_transient_scaling.py verify --results "$capture/{matrix_dir.name}"',
                          f'python Tools/transient_history.py verify --results "$capture/{history_dir.name}"',
                          f'python Tools/transient_intervals.py verify --results "$capture/{detail_dir.name}" --supplement "$capture/{extra_path.name}" '
                          f'--report "$capture/{detail_summary.name}"',
                          f'python Tools/audit_transient_lifetimes.py verify --results "$capture/{life_dir.name}"',
                          f'python Tools/report_transient_scaling.py --matrix "$capture/{matrix_dir.name}" --history "$capture/{history_dir.name}" '
                          f'--detail "$capture/{detail_dir.name}" --detail-summary "$capture/{detail_summary.name}" --life "$capture/{life_dir.name}" '
                          '--output docs/transient-gpu-memory-audit.html'])
    inventory = table(["测量", "独立进程", "输入控制与可判定的问题"], [
        ["主矩阵普通配置", ordinary, "按同一后端和同一工作图比较旧版与本版的低干扰时间"],
        ["主矩阵统计配置", len(s.records)-ordinary, "在独立进程采集 CPU 阶段、内存快照与驱动预算"],
        ["历史原形状", len(history), "保留两版提交前的失败阶段及完成数"],
        ["完整事件采集", detail["attempted"], "重放真实区间、别名交接、放置和退休事件"],
        ["操作数补采", supplement["processes"], "对照相同工作量及输出，补足原记录缺少的绑定证据"],
        ["真实寿命补充实验", lifetimes["completed"], "分别验证实际同时存活数、物理区间及两版耗时"],
    ])
    source = section("method", "测量口径与离线复算", scope, inventory +
                     notes("工作图的四段为 CPU 墙钟区间，分别是构图、同步提交调用、主机等待完成点和输出读回校验。"
                           "逐图预算是驱动报告的域级状态，会受同域其他用途影响；图内已提交字节、暂存页保留容量、虚拟可放范围和像素有效载荷分别列出。"
                           "本机离屏结果只覆盖列出的负载、两版及此适配器。")
                     + notes("将证据包解压到同一目录。在仓库根的 PowerShell 中把 $capture 设为解压目录，再运行下列命令。报告内嵌 JSON 数据区的 ID 为 transient-audit-data；"
                             "含矩阵逐图摘要、历史处置、详细重放表及观测成本，可在断网时读取。")
                     + f"<pre>{esc(commands)}</pre>")
    parts = [intro, decisions(s, by_id, detail["paired"], lifetimes, adapter),
             texture_section(s), lifetime_section(lifetimes), small_section(s, by_id), costs_section(s, by_id),
             compare_section(s, by_id, detail["paired"]), tradeoffs(s), observation_section(s, mirror, process_times),
             history_section(history), evidence_tables(tables), ledger(s), source]
    anchors = [("findings","结果"),("decisions","逐项建议"),("textures","纹理"),("lifetimes","真实寿命"),("buffers","缓冲与常量"),("uploads","上传与退休"),
               ("sync","碎片与同步"),("tradeoffs","时间代价"),("observations","观测开销"),("history","历史复跑"),
               ("intervals","区间"),("matrix","完整矩阵"),("method","复算")]
    links = ''.join(f'<a href="#{a}">{label}</a>' for a,label in anchors)
    search = """const box=document.getElementById('search'), out=document.getElementById('matches');
const cases=Array.from(document.querySelectorAll('.case'));
function filter(){const q=box.value.trim().toLowerCase();let n=0;for(const c of cases){
c.hidden=!c.dataset.label.toLowerCase().includes(q);if(!c.hidden)n++;}out.textContent=n+' 个输入';}
box.addEventListener('input',filter);filter();"""
    return (f'<!doctype html><html lang="zh-CN"><head><meta charset="utf-8">'
            f'<meta name="viewport" content="width=device-width, initial-scale=1"><title>临时 GPU 资源的显存与提交成本</title>'
            f'<style>{STYLE}</style></head><body><header><small>CascadedEngine · GPU 内存审计 GM-10F</small>'
            '<h1>临时 GPU 资源的显存与提交成本</h1><p>从一张 2K 浮点纹理、一千个小缓冲和一次超页上传开始，'
            '追踪实际占用的内存、命令提交和安全回收。</p></header>'
            f'<nav aria-label="报告章节">{links}</nav><main>{"".join(parts)}</main>'
            f'<script id="transient-audit-data" type="application/json">{embedded}</script>'
            f'<script>{search}</script></body></html>\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("matrix", "history", "detail", "detail-summary", "life", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    page = make_report(args.matrix, args.history, args.detail, args.detail_summary, args.life)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(page, encoding="utf8", newline="\n")
    print(f"{args.output}: {len(page.encode('utf8')):,} bytes")


if __name__ == "__main__":
    main()
