"""Prove that individually damaged copies fail semantic checks, even before hash verification."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

import gpu_sync as gs
import transient_intervals as intervals
from audit_transient_scaling import TEST
from transient_scaling_check import process
from transient_scaling_plan import plan


def edit_field(path, line_match, field, change):
    lines = path.read_text(encoding="utf8").splitlines(keepends=True)
    for i, line in enumerate(lines):
        if not line_match(line):
            continue
        match = re.search(rf"(?<!\w){field}=([^\s]+)", line)
        if match:
            value = str(change(match[1]))
            gs.require(value != match[1], f"mutation of {field} did not change the source")
            lines[i] = line[:match.start(1)] + value + line[match.end(1):]
            path.write_text("".join(lines), encoding="utf8")
            return
    raise ValueError(f"missing mutation target {field} in {path.name}")


def verify_copy(mode, root, run):
    if mode == "receipt-set":
        from transient_scaling_check import check_denominator
        check_denominator(gs.read(root/"plan.json"), root/"receipts")
    elif mode == "matrix-case":
        e = next(e for e in plan() if e["id"] == run)
        process(root, e, gs.read(root/"builds.json"))
    elif mode == "detail-case":
        job = next(j for j in intervals.plan() if j["path"] == run)
        intervals.verify_case(root, job, gs.read(root/"build.json"))
    else:
        raise ValueError("unknown copy validator")


def reject(label, run, root, mode, reasons):
    cmd = [sys.executable, "-X", "utf8", __file__, "--verify-copy", mode, "--root", str(root), "--run", run]
    result = subprocess.run(cmd, capture_output=True, text=True, encoding="utf8", timeout=60)
    reason = (result.stdout + result.stderr).strip().splitlines()[-1] if result.returncode else ""
    gs.require(result.returncode and any(r in reason for r in reasons),
               f"{label}/{run}: expected semantic rejection, got exit={result.returncode}: {reason}")
    print(f"REJECT {label} {run} exit={result.returncode}: {reason}", flush=True)
    return dict(mutation=label, run=run, exit=result.returncode, rejection=reason)


def check(matrix, detail):
    entries = plan()
    wanted = next(e for e in entries if e["detail"] and e["api"] == "d3d12" and e["version"] == "current"
                  and e["case"]["kind"] == "frequency-hot")
    key = wanted["id"]
    builds = gs.read(matrix/"builds.json")
    checks = []
    with TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work/"receipts").mkdir()
        gs.write(work/"builds.json", builds)
        receipt = work/"receipts"/(key + ".json")
        shutil.copy2(matrix/"receipts"/receipt.name, receipt)
        shutil.copytree(matrix/key, work/key)
        path = work/key/"test_output"/f"{TEST}.log"
        original = path.read_bytes()
        process(work, wanted, builds)
        graph1 = lambda s: "event=graph rep=1 graph=0 " in s
        from transient_scaling_check import records
        src = records(original.decode("utf8", errors="replace"), "[F-AUDIT] ")
        first = gs.one(gs.select(src, "graph", rep=0, graph=0), "first completion")
        cases = [
            ("binding", lambda s: "event=op " in s and "op=dispatch " in s, "source", lambda _: 0, ["binding"]),
            ("input", lambda s: "event=case " in s, "size", lambda x: int(x)+4, ["case/adapter"]),
            ("signal", graph1, "direct", lambda _: first["direct"], ["stale direct timeline"]),
            ("output", graph1, "weighted", lambda x: int(x)+1, ["GPU output"]),
            ("timing", graph1, "submitNs", lambda x: int(x)+1, ["submit time"]),
            ("planning", lambda s: "[F-STAGE]" in s and "name=compile " in s, "name", lambda _: "unrelated",
             ["planning phase", "missing native CPU"]),
        ]
        for label, pred, field, change, reasons in cases:
            path.write_bytes(original)
            edit_field(path, pred, field, change)
            checks.append(reject(label, key, work, "matrix-case", reasons))
        path.write_bytes(original)
    # Copy the complete pre-registered receipt inventory into its own directory.
    # The process content scorer above and the denominator scorer stay independent.
    with TemporaryDirectory() as tmp:
        from transient_scaling_check import check_denominator
        source, group = matrix / "receipts", entries
        failed = next((e for e in entries if gs.read(source / (e["id"] + ".json"))["exit"]), None)
        if failed is None:
            # A controlled failure is also a real attempt: use the detailed block
            # rejection with its successful same-process retry as the receipt unit.
            group = [dict(id=j["path"].replace("/", "--")) for j in intervals.plan()]
            target = next(j for j in intervals.plan() if j["path"].endswith("-retry"))
            data = (detail/target["path"]/"test_output"/f"{target['test']}.log").read_text(encoding="utf8")
            gs.require(re.search(r"status=[25] error=[1-9]", data), "no actual controlled block failure")
            failed = dict(id=target["path"].replace("/", "--"))
            source = Path(tmp) / "detailed"
            source.mkdir()
            for row in gs.read(detail / "attempts.json"):
                gs.write(source / (row["path"].replace("/", "--") + ".json"), row)
        copy = Path(tmp) / "receipts"
        shutil.copytree(source, copy)
        gs.write(Path(tmp)/"plan.json", group)
        check_denominator(group, copy)
        (copy / (failed["id"] + ".json")).unlink()
        checks.append(reject("missing-failure", failed["id"], Path(tmp), "receipt-set", [failed["id"]]))
    job = next(j for j in intervals.plan() if j["api"] == "d3d12" and j["options"].get("CA_CACHE_MODE") == "gate")
    with TemporaryDirectory() as tmp:
        work = Path(tmp)
        folder = work/job["path"]
        shutil.copytree(detail/job["path"], folder)
        build = gs.read(detail/"build.json")
        gs.write(work/"build.json", build)
        intervals.verify_case(work, job, build)
        path = next(p for p in sorted(folder.glob("sync.*.trace")) if re.search(
            r"^retire .*?\bdirect=[1-9]", p.read_text(encoding="ascii"), re.M))
        edit_field(path, lambda s: s.startswith("retire ") and re.search(r"\bdirect=[1-9]", s),
                   "direct", lambda _: 0)
        checks.append(reject("retirement", job["path"], work, "detail-case",
                             ["retire", "Retire", "proof", "signal"]))
    return checks


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify-copy", choices=("matrix-case","receipt-set","detail-case"))
    parser.add_argument("--root", type=Path)
    parser.add_argument("--run")
    parser.add_argument("--matrix", type=Path)
    parser.add_argument("--detail", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.verify_copy:
        if not args.root or not args.run:
            parser.error("copy verification requires --root and --run")
        verify_copy(args.verify_copy, args.root, args.run)
    else:
        if not all((args.matrix, args.detail, args.output)):
            parser.error("need --matrix, --detail and --output")
        gs.write(args.output, check(args.matrix, args.detail))
