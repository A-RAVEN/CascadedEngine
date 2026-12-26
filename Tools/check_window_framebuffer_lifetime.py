"""Check the native lifetime of two swapchain generations beside a live external framebuffer."""
import argparse
from pathlib import Path
import re
import secrets

import gpu_sync as gs
from buffer_audit_check import segments
from check_framebuffer_lifetime import TEST, expected_digest, creation, in_range
from check_graph_allocations import execute
from check_graph_blocks import events
from gpu_sync import one, require, select


def outputs(log):
    data = events(log, "[fb-cache] ")
    frames = events(log, "[fb-wsi] ")
    header = one(select(data, "width"), "window run header")
    require(header["mode"] == "window", "WSI mode")
    external = select(data, "step")
    require([r["step"] for r in external] == list(range(4)) and all(r["submits"] > 0 for r in external),
            "external workloads")
    outputs = select(data, "verify")
    require([(r["verify"], r["slot"]) for r in outputs] == [(i, j) for i in range(4) for j in range(2)],
            "external results")
    for r in outputs:
        red = 20 + (r["verify"] * 37 + r["slot"] * 89) % 217
        require(r["red"] == red and r["bytes"] == 61*43*4 and r["hash"] == expected_digest(red, 61*43),
                "external pixel contents")
    require([r["frame"] for r in frames] == [0,1,2] and all(r["presents"] == 1 for r in frames),
            "successful presentation before and after resize")
    sizes = [(r["width"], r["height"]) for r in frames]
    require(sizes[0][0] < sizes[1][0] and sizes[0][1] < sizes[1][1] and sizes[1] == sizes[2], "real resized extent")
    for i, r in enumerate(frames):
        red = 32 + i * 29
        expected_bytes = r["width"] * r["height"] * 4 if i != 1 else 0
        require(r["red"] == red and r["bytes"] == expected_bytes and r["hash"] == expected_digest(red, expected_bytes//4),
                "presented pixel contents")
    return external, frames


def native(rows, external, frames):
    ids = sorted({r["g"] for r in select(rows, "attachment")})
    jobs = [external[0], external[1], *frames, external[2], external[3]]
    require(len(ids) == len(jobs), "all native raster graphs")
    graphs = [[r for r in rows if r["g"] == g] for g in ids]
    devices = set()
    for graph, job in zip(graphs, jobs):
        begin = one(select(graph, "begin"), "submission begin")
        end = one(select(graph, "end"), "submission end")
        require(begin["graph"] == job["graph"] and not begin["deferred"] and end["status"] == 3
                and not end["error"] and end["submits"] > 0, "synchronous graph identity")
        devices.add((begin["device"], begin["gen"]))
    require(len(devices) == 1, "backend changed during resize")
    ext = [r["view"] for r in select(graphs[0], "attachment")]
    require(len(ext) == len(set(ext)) == 2, "two distinct external views")
    original = creation(graphs[0], ext, 0)
    for i in (1, 5, 6):
        require([r["view"] for r in select(graphs[i], "attachment")] == ext and
                one(select(graphs[i], "fb_hit"), "external framebuffer hit")["fb"] == original and
                not select(graphs[i], "fb_bind"), "external original across resize and release")
    # Each original cached object is continuously live through the final hit, even if a
    # driver can immediately reuse the same integer handle after destruction.
    held = in_range(rows, select(graphs[0], "fb_bind")[0]["serial"], select(graphs[6], "fb_hit")[0]["serial"])
    require(not select(held, "fb_destroy", fb=original), "external lifetime interrupted")
    surface = None
    entries = [{}, {}]
    for i, r in enumerate(frames):
        g = graphs[i+2]
        acquired = one(select(g, "wsi_acquire"), "real WSI acquisition")
        if surface is None:
            surface = acquired["window"]
        require(acquired["window"] == surface and surface, "same native window")
        attachment = one(select(g, "attachment", slot=0, clear=1), "presented attachment")
        require(select(g, "list", cmd=attachment["cmd"], ok=1), "window command actually submitted")
        view = attachment["view"]
        current = entries[int(i > 0)]
        if view in current:
            hit = one(select(g, "fb_hit"), "swapchain cache hit")
            require(hit["fb"] == current[view] and (hit["width"], hit["height"]) == (r["width"], r["height"]),
                    "reused swapchain framebuffer")
        else:
            attempt = one(select(g, "fb_attempt"), "window framebuffer creation")
            require((attempt["width"], attempt["height"]) == (r["width"], r["height"]), "native window extent")
            current[view] = creation(g, [view], 0)
            require(current[view] != original and view not in ext, "window and external owners")
    ranges = [(select(graphs[2], "end")[0], select(graphs[3], "wsi_acquire")[0]),
              (select(graphs[5], "end")[0], select(graphs[6], "begin")[0])]
    for current, (lo, hi) in zip(entries, ranges):
        interval = in_range(rows, lo["serial"], hi["serial"])
        gone = select(interval, "window_view_destroy")
        views = {r["view"]: r for r in gone}
        require(len(views) == len(gone) and current and current.keys() <= views.keys(), "retired window view generation")
        destroys = select(interval, "fb_destroy")
        require(sorted((r["view"], r["fb"]) for r in destroys) == sorted(current.items()) and
                all(r["reason"] == 2 and r["serial"] < views[r["view"]]["serial"] for r in destroys),
                "exact window framebuffer retirement")
    return destroys[0]


def run(root, probes, offline):
    if not offline:
        gs.manifest(root)
    manifest = gs.read(root/"build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL=" + ("ON" if probes else "OFF") in manifest["config"], "build identity")
    folder = root/"window"
    options = dict(CASCADED_TEST_OFFSCREEN="0", CA_FRAMEBUFFER_MODE="window", CA_FRAMEBUFFER_VARIANT="0")
    if not offline:
        if probes:
            options["CASCADED_GS_SEGMENTS"] = str(1 + secrets.randbelow(1 << 60))
        execute(folder, TEST, "vulkan", **options)
    config = gs.read(folder/"config.json")
    require(config["sha256"] == manifest["binaries"] and config["args"][1:] ==
            ["--backend", "vulkan", "--test", TEST, "--headless", "1", "--report", "report.json"] and
            all(config["env"].get(k) == v for k, v in options.items()), "capture identity")
    gs.regression.check_report(folder/"report.json", [TEST])
    external, frames = outputs((folder/f"test_output/{TEST}.log").read_text(encoding="utf8", errors="replace"))
    if probes:
        hdr = (folder/"sync.0001.trace").read_text().splitlines()[0]
        pool, gen = map(int, re.search(r"pool=(\d+) gen=(\d+)", hdr).groups())
        rows = segments(folder, int(config["env"]["CASCADED_GS_SEGMENTS"]), pool, gen)
        victim = native(rows, external, frames)
        gs.reject(lambda: native([r for r in rows if r is not victim], external, frames), "exact window framebuffer retirement")
    else:
        require(not list(folder.glob("sync.*")), "unexpected instrumentation")
    print("verified real window, resize, release and full readback", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", required=True, type=Path)
    parser.add_argument("--probes", action="store_true")
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    run(args.results.resolve(), args.probes, args.offline)
