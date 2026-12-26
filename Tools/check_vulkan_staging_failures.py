"""Check Vulkan mixed upload rollback and the lifetime of staging used by a gated queue."""
import argparse
from pathlib import Path
import re
import secrets

import gpu_sync as gs
import gpu_sync_lifetime
from buffer_audit_check import segments
from check_graph_allocations import execute
from gpu_sync import one, require, select


def image(log, rows, fault):
    phases = [("initial", True), ("oversized", True), ("pattern", True)]
    if fault:
        phases.append(("injected", False))
    phases.extend((s, False) for s in ("null", "short", "offset", "overflow"))
    phases.append(("retry", True))
    records = re.findall(r"\[image-upload\] (\w+) status=(\d+) error=(\d+) submissions=(\d+) submitted=(\d+) signaled=(\d+)", log)
    require([r[0] for r in records] == [s for s, _ in phases], "phase order")
    require(log.count("[image-upload] verified buffer=64 small=1024 large=67125248") == len(records) and
            "[image-upload] PASS full buffer and image readbacks" in log, "mixed target witnesses")
    for record, (_, valid) in zip(records, phases):
        status, error, count, submitted, signaled = map(int, record[1:])
        if valid:
            require((status, error, submitted, signaled) == (3, 0, 1, 1) and count > 0, "successful copy")
        else:
            require((status, error, count, submitted, signaled) == (5, 10, 0, 0, 0), "atomic rollback")
    if rows is None:
        return
    ends = select(rows, "end")
    require(len(ends) == len(records), "submission inventory")
    live = {}
    for row in rows:
        if row["tag"] == "vpage":
            require(row["res"] not in live, "live staging identity")
            live[row["res"]] = row
        elif row["tag"] == "vfree":
            page = live.pop(row["res"], None)
            require(page and all(row[k] == page[k] for k in ("slot", "alloc", "temporary", "bytes")), "staging return")
    require(not live, "staging leak at exit")
    for end, (phase, valid) in zip(ends, phases):
        g = end["g"]
        require((end["status"], end["error"]) == ((3, 0) if valid else (5, 10)), "submission outcome")
        allocated = select(rows, "vpage", g=g, temporary=1)
        if valid:
            copy = one(select(rows, "copy", g=g), "mixed buffer copy")
            require(copy["size"] == 64 and not copy["dstoffset"], "buffer payload")
            copies = select(rows, "copyimage", g=g)
            regions = [(4096, 4097, 67125248)] if phase == "oversized" else [(16, 16, 1024), (4096, 4097, 67125248)]
            require(sorted((e["width"], e["height"], e["size"]) for e in copies) ==
                    regions and select(rows, "list", g=g), "mixed GPU work")
            slices = select(rows, "vslice", g=g)
            require(sorted((s["res"], s["offset"], s["size"]) for s in slices) ==
                    sorted((op["src"], op["srcoffset"], op["size"]) for op in [copy, *copies]), "mixed staging source")
        else:
            require(all(not select(rows, tag, g=g) for tag in ("list", "signal", "wait", "publish")), "submitted failure")
            canceled = select(rows, "vfree", g=g, reason=2)
            require(sorted((e["res"], e["alloc"], e["bytes"]) for e in allocated) ==
                    sorted((e["res"], e["alloc"], e["bytes"]) for e in canceled), "unsubmitted temporary cleanup")
        if phase == "injected":
            require(len(select(rows, "vstagefault", g=g, action=fault)) == 1 and
                    f"[image-upload] fault={fault} hit=1" in log, "injected failure location")
            if fault in (2, 5):
                abandoned = one(select(rows, "vdiscard", g=g), "unmapped allocation")
                require(abandoned["temporary"] == (fault == 5) and abandoned["alloc"] and abandoned["res"] and
                        not select(rows, "vslice", g=g, res=abandoned["res"]), "unpublished mapping")
            if fault in (3, 6):
                failed = one(select(rows, "vflush", g=g, ok=0), "flush failure")
                one(select(rows, "vslice", g=g, res=failed["res"], offset=failed["offset"],
                           size=failed["size"], temporary=int(fault == 6)), "flush source")
            require(len(select(rows, "vdiscard", g=g)) == int(fault in (2, 5)), "map cleanup count")
    require(len(select(rows, "vstagefault")) == int(bool(fault)), "unexpected injected failure")


def lifetime(log, rows):
    gpu_sync_lifetime.check(log, rows, "vulkan")
    gates = select(rows, "gate")
    for opened in gates[1::3]:
        old = opened["g"]-1
        slot = one(select(rows, "slot", g=old), "held frame slot")["slot"]
        retired = next(r for r in rows if r["tag"] == "retire" and r["slot"] == slot and r["serial"] > opened["serial"])
        require(retired["direct"] and retired["compute"], "dual queue retirement")
        copies = select(rows, "constant_copy", g=old)
        require(copies, "missing old graph constant source")
        for copy in copies:
            one(select(rows, "list", g=old, cmd=copy["cmd"], q=2), "compute constant copy")
            ops = select(rows, "vslice", g=old, res=copy["src"], offset=copy["srcoffset"], size=copy["size"])
            source = one(ops, "old constant allocation")
            require(not any(e["tag"] in ("vfree", "vslice") and e.get("res") == source["res"]
                            and e["serial"] > source["serial"] and e["serial"] < retired["serial"]
                            and (e["tag"] == "vfree" or e["cycle"] != source["cycle"]) for e in rows),
                    "premature staging recycling")
            other = select(rows, "vslice", g=opened["g"])
            require(other and all(e["slot"] != source["slot"] and e["res"] != source["res"] for e in other),
                    "independent staging slot")


def window(log, rows):
    phases = re.findall(r"\[window-upload\] phase=(initial|retry) status=3 error=0 submits=([1-9]\d*) presented=1 imageBytes=(\d+) bufferBytes=64", log)
    require(len(phases) == 2 and [p[0] for p in phases] == ["initial", "retry"] and
            phases[0][2] == phases[1][2] and int(phases[0][2]) > 0 and
            "[window-upload] phase=short status=5 error=10 submits=0 presented=0 pending=1 bufferBytes=64" in log and
            f"[window-upload] verifiedBytes={phases[0][2]} bufferBytes=64 presents=2 shortRejected=1" in log,
            "window contents and recovery")
    if rows is None:
        return
    ends = select(rows, "end")
    require(len(ends) >= 4 and [(e["status"], e["error"]) for e in ends[-3:]] == [(3,0),(5,10),(3,0)],
            "window graph outcomes")
    for end in (ends[-3], ends[-1]):
        g = end["g"]
        one(select(rows, "wsi_acquire", g=g), "swapchain acquisition")
        op = one(select(rows, "copyimage", g=g), "window copy")
        require(op["width"]*op["height"]*4 == op["size"] == int(phases[0][2]) and
                any(e["cmd"] == op["cmd"] for e in select(rows, "list", g=g)), "window copy extent")
        one(select(rows, "copy", g=g, size=64), "window buffer copy")
    require(all(not select(rows, tag, g=ends[-2]["g"]) for tag in
                ("wsi_acquire", "list", "signal", "wait", "publish")), "short window acquire or submit")


def run(root, probes, offline, pre_retirement=False):
    if not offline:
        gs.manifest(root)
        manifest = gs.read(root/"build.json")
        manifest["earlyRetirement"] = 1
        gs.write(root/"build.json", manifest)
    manifest = gs.read(root/"build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL=" + ("ON" if probes else "OFF") in manifest["config"], "wrong build")
    require(manifest.get("earlyRetirement") == (None if pre_retirement else 1), "wrong retirement checks")
    for label in (list(range(7)) + ["gate", "window"] if probes else [0, "window"]):
        folder = root/str(label)
        test = "TestSyncLifetime" if label == "gate" else "TestImageUploadFailure"
        env = dict(CA_VSTAGE_IMAGE_FAULT=str(label)) if isinstance(label, int) and label else {}
        if label == "window":
            test = "TestBackbufferReadback"
            env.update(CASCADED_TEST_OFFSCREEN="0", CASCADED_TEST_EXPECT_BACKBUFFER="accept", CA_VSTAGE_WINDOW="1")
        if not offline:
            if probes:
                env["CASCADED_GS_SEGMENTS"] = str(secrets.randbelow(1 << 60)+1)
            execute(folder, test, "vulkan", **env)
        conf = gs.read(folder/"config.json")
        require(conf["sha256"] == manifest["binaries"] and conf["args"][1:] ==
                ["--backend","vulkan","--test",test,"--headless","1","--report","report.json"] and
                conf["env"].get("CA_VSTAGE_IMAGE_FAULT") == env.get("CA_VSTAGE_IMAGE_FAULT"), "capture identity")
        gs.regression.check_report(folder/"report.json", [test])
        log = (folder/f"test_output/{test}.log").read_text(encoding="utf8", errors="replace")
        rows = None
        if probes:
            hdr = (folder/"sync.0001.trace").read_text().splitlines()[0]
            pool, generation = map(int, re.search(r"pool=(\d+) gen=(\d+)", hdr).groups())
            rows = segments(folder, int(conf["env"]["CASCADED_GS_SEGMENTS"]), pool, generation)
            require(bool(select(rows, "vretirestorage")) == (not pre_retirement), "storage retirement trace format")
        if label == "window":
            require(conf["env"].get("CASCADED_TEST_OFFSCREEN") == "0" and conf["env"].get("CA_VSTAGE_WINDOW") == "1",
                    "window configuration")
            window(log, rows)
        elif label == "gate":
            lifetime(log, rows)
        else:
            image(log, rows, label)
        print("verified", label, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", required=True, type=Path)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--probes", action="store_true")
    parser.add_argument("--pre-retirement", action="store_true", help="read pre-GM-10E evidence only")
    args = parser.parse_args()
    if args.pre_retirement and not args.offline:
        parser.error("--pre-retirement requires --offline")
    run(args.results.resolve(), args.probes, args.offline, args.pre_retirement)
