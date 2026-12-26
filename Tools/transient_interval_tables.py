"""Turn a verified transient_intervals.py summary into standalone, labelled Chinese tables.

build_tables(summary) returns {version, tables, issues}. Each table has an id,
title, scope note, ordered columns ({key, label, unit}) and rows using those
keys. Byte counts are integral; null marks an unavailable observation.
"""
from collections import Counter, defaultdict


def table(key, title, note, columns):
    return dict(id=key, title=title, note=note,
                columns=[dict(key=k, label=name, unit=unit) for k, name, unit in columns], rows=[])


CASE = ("case", "运行定位", "")
GROUP = ("group", "兼容组", "")
RUN = ("step", "阶段序号", "")


def byte_columns(items):
    return [(k, label, "B") for k, label in items]


def maximum(values):
    return max(values, default=None)


def placement(space, constraints, case, data):
    model = data["intervals"]
    blocks = defaultdict(list)
    requests = defaultdict(list)
    for r in model["blocks"]:
        if not r.get("verification"):
            blocks[r["group"]].append(r)
    for r in model["requests"]:
        if not r.get("verification"):
            requests[r["group"]].append(r)
    for group in sorted(set(blocks) | set(requests)):
        values = requests[group]
        all_options = [b for v in values for b in v["before"]]
        by_graph = defaultdict(list)
        for b in blocks[group]:
            by_graph[b["graph"]].append(b)
        # An absent backing from a failed graph is unknown. The native block
        # inventory is counted graph-by-graph, without adding successive cycles.
        totals = [sum(b["committedBytes"] for b in batch) for batch in by_graph.values()
                  if all(b["committedBytes"] is not None for b in batch)]
        known = [s["eventualBacking"] for s in all_options if s["eventualBacking"] is not None]
        space.append(dict(case=case, group=group, requests=len(values), graphs=len(by_graph),
            pending=sum(v["outcome"] == "unplaced" for v in values), nativePeak=maximum(totals),
            unknownBackings=sum(b["committedBytes"] is None for b in blocks[group]),
            virtualFree=maximum(sum(b["free"] for b in v["before"]) for v in values),
            usable=maximum(b["largestAligned"] for b in all_options),
            holes=maximum(b["holes"] for b in all_options), alignLoss=maximum(b["alignmentLoss"] for b in all_options),
            nativeHoles=maximum(b["holes"] for b in known), nativeTail=maximum(b["tail"] for b in known)))
        n = Counter(r["availability"] for r in values)
        grown = [r for r in values if r["outcome"] == "new-block"]
        constraints.append(dict(case=case, group=group, first=n["first-block"], fit=n["compatible-fit"],
            within=n["within-block-fragmentation"], across=n["free-across-blocks"], align=n["alignment"],
            short=n["insufficient-free"], newBlocks=len(grown),
            fragmentedGrowth=sum(r["availability"] == "within-block-fragmentation" for r in grown),
            oversized=sum(v["exceedsEveryExistingBlock"] for v in values),
            otherGroups=sum(v["incompatibleBlocks"] > 0 for v in values)))


def cache_rows(target, protection, case, data):
    steps = data["steps"]
    per_step = defaultdict(list)
    for b in data["pages"]["budgets"]:
        per_step[b["step"]].append(b)
    previous_trim = False
    for i, (step, snapshot, retirement) in enumerate(zip(steps, data["slots"], data["retirements"])):
        decisions = per_step[i]
        created = data["pages"]["createdResident"][i]
        freed = sum(b["freed"] for b in decisions)
        target.append(dict(case=case, step=i, candidates=sum(b["eligiblePages"] for b in decisions),
            active=sum(b["active"] for b in decisions), trimmed=freed, createdBytes=created,
            createdAfterTrim=created if previous_trim else 0, retained=snapshot["retained"],
            temporary=snapshot["temporary"], submitNs=step["submitNs"], waitNs=step["waitNs"],
            retire=retirement["retirementEvent"]))
        if freed:
            previous_trim = True
    for r in data.get("protectedWhilePending", []):
        protection.append(dict(case=case, **{k: r[k] for k in
            ("step", "slot", "sequence", "graphBytes", "temporaryBytes", "direct", "compute")}))


def build_tables(summary):
    """Derive every displayed number from the named observations in the verified summary."""
    space = table("space", "按兼容组复算的容量与可用区间",
        "物理提交峰值取单次图执行中本组已知块之和的最大值。虚拟指标来自申请前区间，"
        "对齐损耗按该次请求的对齐要求计算。物理空洞和尾部把同一时刻的占用投影到最终证实的物理块。",
        [CASE, GROUP, ("requests", "请求", "次"), ("graphs", "含本组的图", "个"), ("pending", "未完成规划", "次"),
         ("unknownBackings", "无物理分配证据的块", "个")] + byte_columns([
             ("nativePeak", "物理提交峰值"), ("virtualFree", "组内最大总可用"), ("usable", "单块最大对齐可放量"),
             ("holes", "单块最大内部空闲总量"), ("alignLoss", "单块最大对齐损耗"), ("nativeHoles", "物理块最大内部空闲总量"),
             ("nativeTail", "物理块最大尾部余量")]))
    limits = table("constraints", "申请受限原因",
        "前六种状态按申请当时的虚拟块分类。块内外部碎片要求同一兼容块总空闲足够且任何连续段均不够。"
        "超出已有块容量、存在其他兼容组是额外标记，可与主分类同时出现。失败后的未绑定块保持缺证。",
        [CASE, GROUP] + [(k, label, "次") for k, label in (
            ("first", "首次申请且尚无兼容块"), ("fit", "已有块可放"), ("within", "块内外部碎片"),
            ("across", "余量分散在多个块"), ("align", "连续段受对齐限制"), ("short", "兼容组总余量不足"),
            ("newBlocks", "本次申请增块"), ("fragmentedGrowth", "因块内外部碎片增块"),
            ("oversized", "超过每个已有块容量"), ("otherGroups", "另有不兼容块"))])
    paths = table("routes", "无需虚拟放置的实际图",
        "每行有生效的采集范围、实际资源绑定及已提交的工作；Vulkan 的其他分配路径由其实际绑定记录给出。",
        [CASE, ("graph", "原生图", ""), ("route", "实际路径", ""), ("bindings", "绑定", "个"), ("commands", "提交的操作", "次")])
    sync = table("sync", "物理重叠、队列依赖与等待",
        "队列图统计包含当次工作图的真实队列等待；逻辑边只计图中消费的显式输入。"
        "必要等待计入移除它就失去该读边顺序、且未证实生产者已经退休的情况。"
        "GS 别名组的交接路径按真实重叠区间计数。GPU 停顿时长尚无独立时戳。",
        [CASE, ("category", "关系", ""), ("edges", "边或区间", "个"), ("waits", "队列等待", "次"),
         ("necessary", "维持此读边所必需", "次"), ("barriers", "原生屏障记录", "条"), ("gpuNs", "GPU 停顿时长", "ns")])
    packing = table("packing", "同图的默认打包与独占对照",
        "每组包含相同 API 内的两种实际放置。常量逐槽轮转；第 0 轮为首次运行，其余轮次保留独立记录。"
        "图物理字节包含图内其他对象，目标页字节范围只覆盖该测量对象。",
        [CASE, RUN, ("mode", "放置", "")] + byte_columns([("target", "目标页字节"), ("graphBytes", "图内物理字节"),
         ("padding", "切片对齐填充"), ("tail", "目标页尾部余量"), ("uploadBytes", "上传有效载荷")]) +
         [("copies", "复制", "次"), ("waits", "等待", "次"), ("barriers", "屏障", "条")])
    upload = table("staging", "Vulkan 暂存的页与超页请求",
        "按提交的槽序列显示。有效载荷、占用和分配容量各自包含的工作不同。CPU 等待为调用方等待完成点的墙钟时间。",
        [CASE, RUN, ("requests", "请求", "次")] + byte_columns([("payload", "有效载荷"), ("occupied", "常驻页占用"),
        ("physical", "进程在用暂存分配"), ("retained", "该槽保留页容量"), ("temporary", "该槽临时分配")]) +
        [("fresh", "新建页", "个"), ("reused", "复用页", "个"), ("tempRequests", "临时请求", "次"), ("waitNs", "CPU 等待", "ns")])
    cache = table("cache", "维护时的退休、裁剪与增长",
        "候选计数来自逐域预算查询。裁剪后新建容量表示同一轨迹中已经观察过裁剪，此后新建的常驻页字节数。"
        "大负载再次出现时仍需结合该步有效载荷判断。退休字段为真实轨迹事件序号。",
        [CASE, RUN, ("candidates", "可裁剪页", "个"), ("active", "触发压力策略的域", "个"),
         ("trimmed", "实际裁剪", "B"), ("createdBytes", "常驻页新建容量", "B"), ("createdAfterTrim", "先前裁剪后新建容量", "B"),
         ("retained", "常驻容量", "B"), ("temporary", "临时分配", "B"), ("submitNs", "CPU 提交", "ns"),
         ("waitNs", "CPU 等待", "ns"), ("retire", "退休事件", "")])
    held = table("protected", "门控期间仍受保护的资源",
        "记录独立执行槽已经推进、旧图的 Compute 完成点仍未满足时的观测。图内物理字节与临时上传分开计量。",
        [CASE, RUN, ("slot", "受保护槽", ""), ("sequence", "槽序列", ""), ("direct", "Direct 信号值", ""),
         ("compute", "Compute 信号值", ""), ("graphBytes", "图内字节", "B"), ("temporaryBytes", "临时上传", "B")])
    for case, data in summary["cases"].items():
        family = case.split("/", 1)[0]
        if "intervals" in data:
            placement(space["rows"], limits["rows"], case, data)
            for g, r in data["intervals"]["withoutVirtualRequests"].items():
                paths["rows"].append(dict(case=case, graph=int(g), route=r["route"], bindings=r["bound"], commands=r["submittedOperations"]))
        if "dependencies" in data:
            groups = defaultdict(list)
            for r in data["dependencies"]:
                cross = r["producerGraph"] != r["graph"]
                groups[("跨图" if cross else "图内") + "，" + {
                    "producer-retired": "生产者已退休", "same-queue": "同一物理队列", "scoped-queue-wait": "目标阶段的队列等待"
                }.get(r["path"], "顺序证据不足")].append(r)
            for category, rows in groups.items():
                sync["rows"].append(dict(case=case, category=category, edges=len(rows),
                    waits=sum(len(r["waits"]) for r in rows), necessary=sum(w["ordersThisProducer"] for r in rows for w in r["waits"]),
                    barriers=None, gpuNs=None))
        elif family == "sync":
            path_counts = Counter(data["handoffPaths"].values())
            sync["rows"].append(dict(case=case, category="全图", edges=len(data["handoffPaths"]),
                waits=len(data["sync"]["gpuWaits"]), necessary=None, barriers=sum(data["sync"]["barriers"].values()), gpuNs=None))
            for category, n in sorted(path_counts.items()):
                sync["rows"].append(dict(case=case, category=category, edges=n, waits=None, necessary=None, barriers=None, gpuNs=None))
        if family in ("constants", "buffers"):
            mode = "独占" if case.endswith("-exclusive") else "默认打包"
            if family == "buffers":
                t, m = data["trace"], data["memory"]
                packing["rows"].append(dict(case=case, step=0, mode=mode, target=t["alignedBytes"], graphBytes=m["aliasBytes"],
                    padding=t["padding"], tail=t["tail"], uploadBytes=data["uploadBytes"], copies=t["copies"],
                    waits=len(t["waits"]), barriers=t["totalBarriers"]))
            else:
                for i, r in enumerate(data["rounds"]):
                    m = r["memory"]
                    packing["rows"].append(dict(case=case, step=i, mode=mode, target=m["targetBytes"], graphBytes=m["aliasBytes"],
                        padding=None, tail=None, uploadBytes=m["payload"], copies=m["copies"], waits=m["waits"], barriers=m["barriers"]))
        if family == "staging":
            for i, (s, t) in enumerate(zip(data["steps"], data["trace"])):
                slot = s["slot"]
                upload["rows"].append(dict(case=case, step=i, requests=slot["requests"], payload=slot["payload"],
                    occupied=slot["occupied"], physical=t["physicalBytes"], retained=slot["capacity"], temporary=slot["temporaryBytes"],
                    fresh=slot["createdPages"], reused=slot["reusedPages"], tempRequests=slot["temporaryRequests"], waitNs=s["end"]["waitNs"]))
        if family == "cache":
            cache_rows(cache["rows"], held["rows"], case, data)
    issues = [dict(path=k, reason=v) for k, v in summary["errors"].items()]
    return dict(version=1, tables=[space, limits, paths, sync, packing, upload, cache, held], issues=issues)
