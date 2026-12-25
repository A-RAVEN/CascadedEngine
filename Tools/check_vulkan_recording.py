"""Vulkan recording failure and accepted-prefix checks. Run with lifetime probes."""
import argparse
from pathlib import Path
import re

import gpu_sync as gs
from gpu_sync import one, require, select


def scope(rows, g, deferred):
    begin = one(select(rows, "begin", g=g), "graph begin")
    end = one(select(rows, "end", g=g), "graph end")
    require(begin["deferred"] == end["deferred"] == deferred, "wrong execution path")
    part = [e for e in rows if e["g"] == g]
    require(part.index(begin) < part.index(end), "execution boundaries")
    return part[part.index(begin):part.index(end)+1]


def checked(rows, mode, ordinal, log):
    deferred = int(mode == "deferred")
    hit = one(select(rows, "fb_inject"), "fault hit")
    g = hit["g"]
    failed = scope(rows, g, deferred)
    end = failed[-1]
    require((end["status"], end["error"], end["submits"]) == (5, 10, 0), "not Failed/Recording")
    require(not any(e["tag"] in {"submit", "list", "signal", "apply_states", "publish", "fb_hit"}
                    for e in failed), "unexpected work or state")
    attempts = select(failed, "fb_attempt")
    draws = select(failed, "draw")
    require(len(attempts) == ordinal and attempts[-1].items() - {("tag", "fb_attempt")} ==
            hit.items() - {("tag", "fb_inject")} and failed.index(attempts[-1]) < failed.index(hit),
            "wrong create ordinal")
    require(len(draws) == ordinal - 1 and
            all(failed.index(attempts[0]) < failed.index(d) < failed.index(hit) for d in draws) and
            any(failed.index(c) < failed.index(attempts[0]) for c in select(failed, "copy")),
            "no recorded prefix")
    reason = one(select(failed, "raster_failure", stage="framebuffer"), "recording stage")
    targets = [(64, 48), (96, 64)]
    if deferred:
        targets.reverse()
    require(failed.index(hit) < failed.index(reason) and reason["pass"] in range(len(targets)) and
            targets[reason["pass"]] == (hit["width"], hit["height"]), "failure cause")
    require(len(select(failed, "fb_rollback")) == (0 if deferred else ordinal - 1),
            "unexpected cache rollback")
    require(f"Vulkan raster pass {reason['pass']} failed at framebuffer: Injected framebuffer creation failure" in log,
            "missing native cause")
    require(f"[fb] mode={mode} ordinal={ordinal} status=5 error=10 submits=0 masks=0/0/0 pointsEmpty=1 released=1" in log
            and "[fb] unchanged=1 recovered=2 buffer=1 clear=2" in log, "incomplete readback and result checks")
    # Readbacks can have their own work. Identify the actual recovery executions by attachment use.
    before = [r for r in rows if r["g"] < g]
    require(select(before, "end", status=1, submits=0) and select(before, "copyimage") and
            select(before, "end", status=3, deferred=deferred), "no empty or transfer control")
    later = sorted({e["g"] for e in select(rows, "attachment") if e["g"] > g})
    require(len(later) == 2, "missing recovery graphs")
    for idx, execution in enumerate(later):
        graph = scope(rows, execution, deferred)
        require(graph[0]["device"] == failed[0]["device"] and graph[0]["gen"] == failed[0]["gen"] and
                graph[-1]["status"] == 3 and graph[-1]["error"] == 0 and graph[-1]["submits"] > 0 and
                select(graph, "submit", ok=1) and select(graph, "apply_states"), "missing recovery submission")
        require(len(select(graph, "attachment", clear=1)) == 2 and
                len(select(graph, "draw")) == (0 if idx else 2), "recovery work")
        kind = "fb_attempt" if deferred or not idx else "fb_hit"
        creations = select(graph, kind)
        require(len(creations) == 2 and {(e["width"], e["height"]) for e in creations} ==
                {(64, 48), (96, 64)}, "cache rollback or hit")
        if not idx:
            require([(e["width"], e["height"]) for e in attempts] ==
                    [(e["width"], e["height"]) for e in creations[:ordinal]], "changed pass sequence")
    return g


def recording(root, mode, ordinal, offline):
    key = f"{mode}-{ordinal}"
    log, rows = gs.evidence(root, key, "vulkan", "TestFramebufferFailure", offline,
                            CASCADED_FB_MODE=mode, CASCADED_FB_ORDINAL=str(ordinal))
    g = checked(rows, mode, ordinal, log)
    def check(data):
        return checked(data, mode, ordinal, log)
    gs.reject(lambda: check([e for e in rows if e["tag"] != "fb_inject"]), "fault hit")
    for tag in ("apply_states", "submit", "publish"):
        i = rows.index(one(select(rows, "end", g=g), "failure end"))
        gs.reject(lambda: check(rows[:i]+[dict(tag=tag, g=g)]+rows[i:]), "unexpected work or state")
    gs.reject(lambda: check([e for e in rows if e["g"] <= g or e["tag"] != "draw"]), "recovery work")
    print(key, "recording and controls passed")


def partial(root, mode, offline):
    key = mode + "-partial"
    _, rows = gs.evidence(root, key, "vulkan", "TestShaderPartial", offline,
                           CASCADED_SNAPSHOT_SYNC=str(int(mode == "sync")))
    log = "\n".join(p.read_text(encoding="utf8", errors="replace") for p in (root/key).rglob("*.log"))
    end = one(select(rows, "end", status=4, error=1), "partial submission")
    part = scope(rows, end["g"], int(mode == "deferred"))
    require(end["submits"] and select(part, "submit", ok=1) and not select(part, "apply_states")
            and not select(part, "publish"), "invalid partial publication")
    signal = one(select(part, "signal", ok=1, q=1, kind=1), "direct timeline signal")
    require(signal["value"] and select(part, "submit", ok=1, q=1, submit=signal["submit"]) and
            f"status=4 error=1 direct={signal['value']} compute=0 " in log, "wrong direct completion point")
    require("typedSnapshotExpired=true allocationRetained=true" in log and
            "pending=true prefix=true suffix=false complete=true retired=true" in log and
            re.search(r"status=4 error=1 direct=[1-9]\d* compute=0 submitted=1 signaled=1 live=true dropped=true pending=true", log),
            "incomplete prefix evidence")
    print(key, "accepted prefix and isolation passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    if not args.offline:
        gs.manifest(args.root)
    for label in ("sync", "deferred"):
        for n in (1, 2):
            recording(args.root, label, n, args.offline)
        partial(args.root, label, args.offline)
