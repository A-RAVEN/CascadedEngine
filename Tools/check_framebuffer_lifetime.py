"""Reconcile Vulkan framebuffer ownership with attached image views and submitted commands."""
import argparse
from pathlib import Path
import re
import secrets

import gpu_sync as gs
from buffer_audit_check import segments
from check_graph_allocations import execute
from check_graph_blocks import events
from gpu_sync import one, require, select

TEST = "TestCacheFramebuffer"


def expected_digest(red, pixels):
    value = 14695981039346656037
    for _ in range(pixels):
        for byte in (red, 0, 0, 255):
            value = ((value ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return value


def content(log, variant, mode):
    data = events(log, "[fb-cache] ")
    w, h = (83, 37) if variant else (47, 31)
    header = one(select(data, "width"), "fixture header")
    require((header["width"], header["height"], header["mode"], header["variant"]) ==
            (w, h, mode, variant), "fixture inputs")
    if mode == "prefix":
        pending = one(select(data, "pending"), "prefix pending")
        require(pending["direct"] > 0 and pending["pending"] == 1 and
                one(select(data, "prefixComplete"), "prefix completed")["quarantined"] == 1, "prefix result")
        return pending["direct"]
    steps = list(range(14)) if mode == "normal" else [*range(6), 9, 10, 11]
    records = select(data, "step")
    require([r["step"] for r in records] == steps and all(r["submits"] and r["graph"] for r in records),
            "synchronous workload")
    expected = [(i, j) for i in range(6) for j in (0, 1)]
    if mode == "rollback":
        expected.extend([(5, 0), (4, 0), (4, 1), (5, 1)])
    expected.extend((i, j) for i in steps[6:] for j in (0, 1))
    pixels = select(data, "verify")
    require([(r["verify"], r["slot"]) for r in pixels] == expected, "readback sequence")
    for r in pixels:
        red = 20 + (r["verify"] * 37 + r["slot"] * 89) % 217
        require(r["bytes"] == w * h * 4 and r["red"] == red and r["hash"] == expected_digest(red, w * h),
                "complete pixel digest")
    return records


def creation(rows, views, owned):
    binds = select(rows, "fb_bind")
    matches = []
    for i, row in enumerate(binds):
        if row["index"] != 0:
            continue
        group = [row]
        for nxt in binds[i + 1:]:
            if not nxt["index"]:
                break
            group.append(nxt)
        if [e["view"] for e in group] == views:
            require([e["index"] for e in group] == list(range(len(views))) and
                    all(e["fb"] == row["fb"] and e["owned"] == owned for e in group), "creation ownership")
            matches.append(row)
    return one(matches, "ordered framebuffer creation")["fb"]


def in_range(rows, start, end):
    return [r for r in rows if start < r["serial"] < end]


def verify_prefix(rows, direct):
    close = one(select(rows, "end", status=4, error=1), "partial result")
    part = [r for r in rows if r["g"] == close["g"]]
    attachments = select(part, "attachment")
    require(len(attachments) == 2 and [r["slot"] for r in attachments] == [0, 1] and
            not attachments[0]["owner"] and attachments[1]["owner"], "actual mixed raster prefix")
    local = attachments[0]["view"]
    fb = creation(part, [r["view"] for r in attachments], 1)
    queue_list = one(select(part, "list", q=1, ok=1, cmd=attachments[0]["cmd"]), "raster command submitted")
    require(attachments[1]["cmd"] == queue_list["cmd"] and select(part, "submit", q=1, ok=1, submit=queue_list["submit"])
            and select(part, "signal", q=1, kind=1, ok=1, submit=queue_list["submit"], value=direct)
            and not select(part, "submit", q=2, ok=1), "accepted raster queue point")
    opened = one(select(rows, "gate", action=1, ok=1), "gate opened")
    done = one(select(rows, "gate", action=2, ok=1), "gate released")
    destroyed = one(select(rows, "fb_destroy", fb=fb), "prefix physical destroy")
    view = one(select(rows, "view_destroy", view=local, local=1), "prefix view destroy")
    require(close["serial"] < opened["serial"] <= done["serial"] < destroyed["serial"] < view["serial"]
            and destroyed["reason"] == 1, "prefix completion before physical release")


def verify_trace(rows, records, mode, variant):
    if mode == "prefix":
        verify_prefix(rows, records)
        return
    graph_ids = sorted({r["g"] for r in select(rows, "attachment")})
    graphs = [[r for r in rows if r["g"] == g] for g in graph_ids]
    by_step = {}
    failed = None
    index = 0
    for graph in graphs:
        begin = one(select(graph, "begin"), "graph begin")
        end = one(select(graph, "end"), "graph end")
        require(not begin["deferred"] and not end["deferred"], "synchronous path")
        if end["status"] == 5:
            require(mode == "rollback" and index == 6 and failed is None, "unexpected recording failure")
            failed = graph
        else:
            require(index < len(records) and end["status"] == 3 and end["error"] == 0 and end["submits"] > 0
                    and begin["graph"] == records[index]["graph"] and end["submits"] == records[index]["submits"],
                    "submitted graph identity")
            by_step[records[index]["step"]] = graph
            index += 1
    require(index == len(records), "missing graph evidence")

    def pair(step):
        rows = select(by_step[step], "attachment")[:2]
        require(len(rows) == 2 and [r["slot"] for r in rows] == [0, 1] and
                rows[0]["cmd"] == rows[1]["cmd"] and all(r["clear"] for r in rows), "ordered color attachments")
        return [r["view"] for r in rows]

    ab, bc, ad = (pair(i) for i in range(3))
    a, b = ab
    c, d = bc[1], ad[1]
    require(bc[0] == b and ad[0] == a and len({a, b, c, d}) == 4, "shared attachment topology")
    initial = []
    for i, views in enumerate((ab, bc, ad)):
        fb = creation(by_step[i], views, 0)
        initial.append(fb)
        require(pair(3+i) == views and one(select(by_step[3+i], "fb_hit"), "repeat hit")["fb"] == fb
                and not select(by_step[3+i], "fb_bind"), "retained original combination")
    require(len(set(initial)) == 3, "simultaneously live framebuffers")
    if mode == "rollback":
        require(failed is not None, "missing rollback graph")
        end = one(select(failed, "end"), "recording failure")
        require(end["submits"] == 0 and end["error"] == 10 and not select(failed, "submit")
                and one(select(failed, "fb_hit"), "preexisting hit")["fb"] == initial[0], "unsubmitted cache transaction")
        new_pairs = [list(reversed(ab)), [c, d]]
        failed_pass = one(select(failed, "raster_failure", stage="framebuffer"), "failing source pass")["pass"]
        require(failed_pass in (1, 2), "new combination triggered fault")
        recorded = new_pairs[2 - failed_pass]
        views = [e["view"] for e in select(failed, "attachment")]
        require(views in (ab + recorded, recorded + ab) and
                len(select(failed, "fb_attempt")) == 2, "recorded one successful new combination")
        inserted = creation(failed, recorded, 0)
        require(select(failed, "fb_inject") and one(select(failed, "fb_destroy", reason=3), "rollback destroy")["fb"] == inserted
                and one(select(by_step[9], "fb_hit"), "surviving hit")["fb"] == initial[0], "rollback preserved original cache")
        for step, views in zip([10,11], new_pairs):
            require(pair(step) == views and creation(by_step[step], views, 0), "fresh creation after rollback")
        return
    invalidation = in_range(rows, one(select(by_step[5], "end"), "warm end")["serial"],
                           one(select(by_step[6], "begin"), "next begin")["serial"])
    destroyed = select(invalidation, "fb_destroy")
    gone = one(select(invalidation, "view_destroy", view=b, local=0), "owner view destroyed")
    require(sorted(e["fb"] for e in destroyed) == sorted(initial[:2])
            and all(e["view"] == b and e["reason"] == 2 and e["serial"] < gone["serial"] for e in destroyed),
            "exact owner invalidation")
    require(pair(6) == ad and one(select(by_step[6], "fb_hit"), "unrelated original hit")["fb"] == initial[2],
            "unrelated cache survived")
    replacement = pair(7)[1]
    require(pair(7) == [a, replacement] and pair(8) == [replacement, c] and pair(9) == [d, a]
            and replacement not in {a, b, c, d}, "distinct simultaneously owned replacement")
    for i in (7, 8, 9):
        creation(by_step[i], pair(i), 0)
    for i in range(10, 14):
        part = by_step[i]
        views = pair(i)
        attachments = select(part, "attachment")
        local = [r["view"] for r in attachments[:2] if not r["owner"]]
        expected = views if not i % 2 else [views[variant]]
        require(local == expected and len(select(part, "draw")) == len(expected), "sampled graph-local attachments")
        fb = creation(part, views, 1)
        # Traces emitted during readback can share the most recent execution number.
        # Select destruction after this creation and before any later incarnation of that handle.
        born = next(r["serial"] for r in select(part, "fb_bind", fb=fb, index=0))
        reborn = min((r["serial"] for r in select(rows, "fb_bind", fb=fb, index=0) if r["serial"] > born),
                     default=rows[-1]["serial"]+1)
        died = one(select(in_range(rows, born, reborn), "fb_destroy", fb=fb), "owned object destroyed once")
        require(died["reason"] == 1, "executor destruction reason")
        for view in local:
            view_gone = next((r for r in select(rows, "view_destroy", view=view, local=1) if r["serial"] > born), None)
            require(view_gone and died["serial"] < view_gone["serial"], "executor framebuffer before view")


def run(root, probes, offline):
    if not offline:
        gs.manifest(root)
    build = gs.read(root/"build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL=" + ("ON" if probes else "OFF") in build["config"], "build identity")
    cases = [(0, "normal"), (1, "normal")]
    if probes:
        cases.extend([(0, "rollback"), (0, "prefix")])
    for variant, mode in cases:
        folder = root/f"{mode}-{variant}"
        options = dict(CA_FRAMEBUFFER_MODE=mode, CA_FRAMEBUFFER_VARIANT=str(variant))
        if not offline:
            if probes:
                options["CASCADED_GS_SEGMENTS"] = str(1 + secrets.randbelow(1 << 60))
            execute(folder, TEST, "vulkan", **options)
        config = gs.read(folder/"config.json")
        require(config["sha256"] == build["binaries"] and config["args"][1:] ==
                ["--backend","vulkan","--test",TEST,"--headless","1","--report","report.json"] and
                config["env"]["CA_FRAMEBUFFER_MODE"] == mode and config["env"]["CA_FRAMEBUFFER_VARIANT"] == str(variant)
                and config["env"]["CASCADED_TEST_OFFSCREEN"] == "1", "capture identity")
        gs.regression.check_report(folder/"report.json", [TEST])
        log = (folder/f"test_output/{TEST}.log").read_text(encoding="utf8", errors="replace")
        records = content(log, variant, mode)
        if probes:
            hdr = (folder/"sync.0001.trace").read_text().splitlines()[0]
            pool, gen = map(int, re.search(r"pool=(\d+) gen=(\d+)", hdr).groups())
            rows = segments(folder, int(config["env"]["CASCADED_GS_SEGMENTS"]), pool, gen)
            verify_trace(rows, records, mode, variant)
            if mode == "normal":
                raster = sorted({r["g"] for r in select(rows, "attachment")})
                victim_view = select(rows, "attachment", g=raster[0])[1]["view"]
                window = in_range(rows, one(select(rows, "end", g=raster[5]), "warm")["serial"],
                                  one(select(rows, "begin", g=raster[6]), "reuse")["serial"])
                damaged = select(window, "fb_destroy", reason=2, view=victim_view)[0]
                gs.reject(lambda: verify_trace([r for r in rows if r is not damaged], records, mode, variant),
                          "exact owner invalidation")
                hit = one(select(rows, "fb_hit", g=raster[6]), "unrelated original hit")
                gs.reject(lambda: verify_trace([dict(r, fb=damaged["fb"]) if r is hit else r for r in rows],
                                               records, mode, variant), "unrelated cache survived")
            elif mode == "prefix":
                gs.reject(lambda: verify_prefix([dict(r, reason=4) if r["tag"] == "fb_destroy" else r for r in rows],
                                                records), "prefix completion before physical release")
        else:
            require(not list(folder.glob("sync.*")), "unexpected probes")
        print("verified", mode, variant, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", required=True, type=Path)
    parser.add_argument("--probes", action="store_true")
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    run(args.results.resolve(), args.probes, args.offline)
