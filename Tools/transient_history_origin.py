"""Read the original survey's receipts and outcomes without treating them as new measurements."""
from pathlib import Path
import math
import re
import shutil

import gpu_sync as gs


def import_originals(source, dest):
    dest.mkdir(parents=True)
    for wave in ("v2", "v3"):
        here = source / wave
        for rc in sorted(here.glob("*.json")):
            folder = rc.with_suffix("")
            if not folder.is_dir():
                continue
            target = dest / wave / folder.name
            target.mkdir(parents=True)
            for name in ("report.json", "test_output/TestGraphFootprint.log", "memory.json"):
                (target / name).parent.mkdir(exist_ok=True, parents=True)
                shutil.copy2(folder / name, target / name)
            shutil.copy2(rc, target / "launch.json")
    gs.write(dest / "source-hashes.json", {p.relative_to(dest).as_posix(): gs.sha(p) for p in dest.rglob("*") if p.is_file()})


def originals(root):
    result = {}
    for rc in sorted(root.glob("*/*/launch.json")):
        folder = rc.parent
        wave = folder.parent.name
        meta = gs.read(rc)
        opts = meta["env"]
        api = opts["CASCADED_GPU_MEMORY_BACKEND"]
        k = opts["AUDIT_KIND"]
        kind = {"buf": "buffer", "compute": "compute", "cycle": "cycle", "tex": "sampled" if wave == "v3" else "texture"}[k]
        size, n = int(opts["AUDIT_SIZE"]), int(opts["AUDIT_N"])
        key = api, kind, n, size
        gs.require(wave in ("v2", "v3") and folder.name == f"{api}-{k}-{n}-{size}" and api in gs.APIS and
                   (wave != "v3" or k == "tex") and key not in result, "original survey input identity")
        report = gs.one(gs.regression.read_report(folder / "report.json"), "original process report")
        log = (folder / "test_output/TestGraphFootprint.log").read_text(encoding="utf8", errors="replace")
        stages = [dict(status=int(s), error=int(e), submits=int(q)) for s,e,q in re.findall(
            r"\[audit\] status=(\d+) err=(\d+) submissions=(\d+)", log)]
        gs.require(stages and report["name"] == "TestGraphFootprint", f"{key} original graph results")
        refused = report["status"] == "fail"
        gs.require((refused and report["exit_code"] and
                    f"process exit {report['exit_code']};" in meta.get("error", "") and
                    stages[-1]["error"] and not stages[-1]["submits"]) or
                   (not refused and report["status"] == "pass" and meta["exit"] == report["exit_code"] == 0
                    and all(s["status"] == 3 and s["submits"] and not s["error"] for s in stages)),
                   f"{key} original outcome disagrees with receipt")
        samples = gs.read(folder / "memory.json")
        gs.require(all(s["run"] == opts["CASCADED_GPU_MEMORY_RUN"] and s["backend"] == api for s in samples)
                   and samples[0]["phase"] == "baseline", f"{key} original statistics identity")
        start = re.search(r"\[audit\] (\w+) (\w+) (\d+) (\d+) slots=(\d+)", log)
        gs.require(start and start.groups()[:4] == (api, k, str(n), str(size)), f"{key} original test input")
        slots = int(start[5])
        attempts = [int(v) for v in re.findall(r"\[audit\] execute (\d+)", log)]
        complete = [(int(i), int(b)) for i,b in re.findall(r"\[audit\] complete (\d+) verifiedBytes=(\d+)", log)]
        gs.require(slots == len(samples[0]["contexts"]) > 0 and attempts == list(range(len(stages))) and
                   (refused or len(stages) == (slots * 3 if k == "cycle" else 1)), f"{key} original attempt inventory")
        done = len(stages) - int(refused)
        gs.require(complete == [(i, n*size if k == "compute" else 0) for i in range(done)], f"{key} original completion")
        phases = ["baseline"]
        for i in attempts:
            phases.append(f"{i}.submitted")
            if i < done:
                phases.append(f"{i}.complete")
        gs.require([s["phase"] for s in samples] == phases, f"{key} original memory observations")
        adapter = re.search(r"\[adapter\] (\d+) (\d+) (\d+)", log)
        result[key] = dict(refused=refused, status=report["status"], exit=report["exit_code"], stages=stages,
                           location=folder.relative_to(root).as_posix(), run=opts["CASCADED_GPU_MEMORY_RUN"],
                           adapter=list(map(int, adapter.groups())) if adapter else None)
    expected = gs.read(root / "source-hashes.json")
    actual = {p.relative_to(root).as_posix(): gs.sha(p) for p in root.rglob("*")
              if p.is_file() and p.name != "source-hashes.json"}
    gs.require(expected == actual, "original survey evidence hash mismatch")
    return result


def history_pixels(path, side, count):
    """Apply triangle coverage, bilinear texel weights and RGBA8 conversion at every output pixel."""
    rgba = path.read_bytes()
    gs.require(len(rgba) == 32 * 32 * 4, "historical final target extent")
    # NDC vertices from the historical triangle. Both backends present top-left
    # image coordinates (the Vulkan raster viewport uses negative height).
    vertices = [(-.4, -.5), (.3, .2), (.2, .6)]
    background = (.01 * (count-1), .03, .04, 1.)
    ink = (1., 0., 0., 1.)

    def covered(x, y):
        x, y = 2 * (x + .5) / side - 1, 1 - 2 * (y + .5) / side
        return all((b[0]-a[0])*(y-a[1]) - (b[1]-a[1])*(x-a[0]) >= 0
                   for a, b in zip(vertices, vertices[1:]+vertices[:1]))

    def tap(value):
        pos = (value + .5) * side / 32 - .5
        lo = math.floor(pos)
        return ((lo, lo + 1 - pos), (lo+1, pos-lo))

    for y in range(32):
        for x in range(32):
            fraction = sum(wx*wy for xx,wx in tap(x) for yy,wy in tap(y) if covered(xx, yy))
            offset = (32*y+x)*4
            for channel, (clear, solid) in enumerate(zip(background, ink)):
                linear = 255 * (fraction * solid + (1-fraction) * clear)
                # At exact half-integer boundaries 8-bit UNORM may select either neighbor.
                actual = rgba[offset + channel]
                gs.require(abs(actual - linear) <= .50001,
                           f"historical final pixel ({x},{y}) channel {channel}: expected {linear:g}, observed {actual}")
    return len(rgba) // 4
