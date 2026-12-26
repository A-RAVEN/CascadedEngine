"""Build the offline handbook page from verified summaries, without external assets."""
import argparse
from collections import Counter,defaultdict
import json
from pathlib import Path

import gpu_sync as gs
import buffer_workloads as w
from buffer_audit_check import coverage
from audit_d3d12_buffer_pool import plan
from gpu_sync import require


def report(capture, summary, normal, output):
    matrix = gs.read(capture/"matrix.json")
    results = gs.read(summary)
    require(coverage(matrix) == "complete" and results["scope"]=="complete", "partial probe matrix")
    runs = results["runs"]
    ordinary = gs.read(normal)
    require(ordinary["scope"] == "complete" and plan(matrix,True) == [r["job"] for r in ordinary["runs"]],
            "partial ordinary matrix")
    require(ordinary["adapter"] == results["adapter"] and len(ordinary["runs"]) ==
            sum(t["pressure"] and not t["controlled"] for t in matrix["traces"].values()), "ordinary coverage")
    require([r["job"] for r in runs] == matrix["jobs"] and results["negative"], "unverified inventory")
    for r in ordinary["runs"]:
        ref = gs.one([v for v in runs if v["job"]==r["job"]],"ordinary pairing")
        require(all(ref[k] == r[k] for k in ("adapter","input","graphs","objects","uploaded","readBytes","content")),
                f"ordinary work {r['folder']}")
        target = gs.one([v for v in runs if v["job"]==[r["job"][0],"detail",0,"current"]],"ordinary detail")
        require(r["snapshotDigest"]==target["snapshotDigest"], "ordinary actual slices")
        require([s[:2] for s in r["samples"]] ==
                [["replay"+str(s["event"]),s["pages"]] for s in target["states"]], "ordinary actual pages")
    adapter = results["adapter"]
    luid = adapter[0] | (adapter[1] << 32)
    device = gs.one([name for name,identity in gs.read(capture.parent/"adapters.json") if identity==luid],
                    "DXGI device")
    results["deviceName"] = device
    results["failures"] = sum(gs.read(capture/f"r{j:03}.json")["exit"] != 0 for j in range(len(runs)))
    require(not results["failures"], "failed processes")
    results["ordinary"] = len(ordinary["runs"])
    results["inputs"] = {}
    for name,t in matrix["traces"].items():
        begin = next(i for i,step in enumerate(t["steps"]) if step[:2]==["phase",w.PHASES.index("cold")])
        rows = [row for row in t["steps"][begin:] if row[0]=="new" and row[-1]==34]
        sizes = [n*stride for _,_,n,stride,_ in rows]
        reads = Counter(i for op,i,*_ in t["steps"] if op=="read")
        copies = Counter(i for op,i,*_ in t["steps"] if op=="verify")
        layouts = defaultdict(Counter)
        for index,(op,i,n,stride,usage) in enumerate(t["steps"]):
            if op == "new":
                layouts[index>=begin,stride,usage].update(objects=1, elements=n, srv=int(reads[i]>0),
                                                         reads=reads[i], raw=int(copies[i]>0), copies=copies[i])
        levels = [[main,stride,usage,v] for (main,stride,usage),v in sorted(layouts.items())]
        results["inputs"][name] = dict(seed=t["seed"],rounds=t["rounds"],kind=t["kind"],layouts=levels,
                                      pressure=t["pressure"],control=t["controlled"],
                                      lengths=len(set(sizes)),minimum=min(sizes),maximum=max(sizes),
                                      strides=sorted({r[3] for r in rows}),digest=w.digest(t))
    results["advice"] = ("建议保留现行共页。冷热隔离需看具体跨队列冲突，寿命隔离要同时核算低水位收益和重新建页。"
                         "尺寸分级只有在减少的碎片能够抵消额外占页时才值得采用。"
                         "当前最后一个租约归还就移除空页，底层堆仍可能保留。单一页容量的数据不足以决定扩页或延迟回收。")
    for r in runs:
        require(r["input"]==results["inputs"][r["job"][0]]["digest"], "summary input")
        # Elide repeated absolute clock origins. Relative durations stay in nanoseconds.
        for stage in r["stages"]:
            del stage["start"]
    data = json.dumps(results,ensure_ascii=False,separators=(",",":")).replace("</","<\\/")
    template = Path(__file__).with_name("d3d12_buffer_report.html").read_text(encoding="utf8")
    output.write_bytes(template.replace("<!--RESULTS-->",data).encode())
    print(len(runs),"replays,",results["ordinary"],"ordinary comparisons,",results["adapter"],gs.sha(output))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("capture","summary","normal","output"):
        parser.add_argument(name,type=Path)
    report(**vars(parser.parse_args()))
