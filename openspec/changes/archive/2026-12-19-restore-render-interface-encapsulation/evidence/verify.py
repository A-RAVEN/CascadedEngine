"""Cross-check fresh run directories and module identities. Run from the repository root."""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read(path):
    return json.loads(path.read_text("utf-8-sig"))


def check(ok, detail):
    if not ok:
        raise ValueError(detail)


def reports(root, count):
    cases = sorted(root.glob("*/status.json"))
    check(len(cases) == count, root)
    return {p.parent.name: sha(p) for p in cases}


parser = argparse.ArgumentParser(description=__doc__)
for name in ("build", "debug_build", "debug_increment", "graphs", "debug", "cef", "resize"):
    parser.add_argument("--" + name, type=Path, required=True)
args = parser.parse_args()
evidence = Path(__file__).resolve().parent
base = Path("openspec/changes/archive/2026-12-19-repair-cef-editor-integration/evidence")
sys.path.insert(0, str(Path("Tools").resolve()))
from check_cef_integration import FAULTS

summary = read(args.cef / "summary.json")
cases = summary["cases"]
check(len(cases) == 19 and not any("failure" in case for case in cases.values()), "CEF failures")
baseline = read(base / "acceptance.json")
check(len(baseline["cases"]) == 17, "baseline matrix")
for key, case in baseline["cases"].items():
    check(cases[key].get("expected_failure") == case.get("expected_failure"), key)
for api in ("vulkan", "d3d12"):
    check(cases[api + "-fail-resize"]["expected_failure"] == "E_CEF_RESIZE_FAILURE_RED", api)
    live = cases[api + "-live"]
    check(live["verified_consecutive_rows_min"] >= 120 and live["test_assertion_p95_us"] <= 16667, api)
    check(live["input_lag"] <= 2 and live["progress"] >= 100 and live["reversals"] == 0, api)
for key, case in cases.items():
    api, mode = key.split("-", 1)
    raw, = read(args.cef / key / "status.json")
    check(raw["name"] == ("TestEditorImGuiShell" if mode == "shell" else "TestCefWebPanel"), key)
    if mode in FAULTS:
        code, signature = FAULTS[mode]
        check(raw["status"] == "fail" and raw["exit_code"] == 1 and case["expected_failure"] == code
              and raw["error"].startswith(code + ":") and re.search(signature, raw["error"]), raw)
    else:
        check(raw["status"] == "pass" and raw["exit_code"] == 0, raw)
    if mode not in FAULTS:
        check(case["descriptor_device_attempts"] == (1 if api == "vulkan" else 0), key)
resize = read(args.resize / "result.json")
check(set(resize) == {"vulkan", "d3d12"}, "incomplete pair of traces")
proof = {"builds": {}, "reports": {"cef": reports(args.cef, 19)}, "baseline": {}}
for name in ("acceptance.json", "resize.json", "prepare.py", "measure.py"):
    proof["baseline"][name] = sha(base / name)
old = (base / "measure.py").read_text("utf8")
check(old.replace("CEF descriptor device create", "External texture descriptor device create")
      == (evidence / "measure.py").read_text("utf8"), "only source of device count should change")
for build in (args.build, args.debug_build):
    check("BUILD SUCCESSFUL" in build.read_text("utf8", errors="replace"), build)
    proof["builds"][build.name] = sha(build)
increment = args.debug_increment.read_text("utf8", errors="replace")
check("Linking CXX executable bin\\GPUBackendTester.exe" in increment and "FAILED:" not in increment, args.debug_increment)
proof["builds"][args.debug_increment.name] = sha(args.debug_increment)
for root, preset, count in ((args.graphs, "x64-relWithDebugInfo", 8), (args.debug, "x64-debug", 12)):
    proof["reports"][preset] = reports(root, count)
    graphs = read(root / "result.json")
    for name, digest in graphs["modules"].items():
        check(sha(Path("out/build", preset, "bin", name)) == digest, name)
        if count == 8:
            check(summary["modules"][name] == digest, name)
    for api in ("vulkan", "d3d12"):
        expected = {"TestExternalTextureTransfer", "TestGraphTransfers", "TestOrdinaryGraphRetirement", "TestDeferredGraphQueues"}
        check(set(graphs[api]) == (expected if count == 8 else expected | {"partial", "wait"}), api)
        for key, entry in graphs[api].items():
            report = entry["report"]
            check(report["exit_code"] == 0 and report["status"] == "pass", report)
            suffix = "-" + key if key in ("partial", "wait") else ""
            case, = read(root / (api + "-" + report["name"] + suffix) / "status.json")
            check(case == report, report)
            if report["name"] == "TestExternalTextureTransfer":
                raw = (root / (api + "-" + report["name"] + suffix) / "test_output" /
                       "TestExternalTextureTransfer.log").read_text("utf8", errors="replace")
                check(all(line in raw for line in entry["details"]), key)
                check("browser modules absent" in raw and "actual width mismatch" in raw
                      and "actual format mismatch" in raw and "missing transfer destination usage" in raw, key)
                if count == 12:
                    check("prior reader gate=1" in raw and "independent gate still held=1" in raw, key)
                if suffix:
                    check("fresh borrow after" in raw and "status=4" in raw, key)
    proof[preset] = graphs
for name, digest in summary["modules"].items():
    check(sha(Path("out/build/x64-relWithDebugInfo/bin", name)) == digest, name)
for api, trace in resize.items():
    check(sha(args.resize / api / "capture.tracy") == trace["sha256"], api)
    for name, digest in trace["modules"].items():
        check((summary["modules"][name] == digest) == (name != "Scripting.Managed.dll"), name)
    rows = trace["timings"]
    check([item["width"] for item in rows] == list(range(364, 421, 8)) + [356], api)
    check(all(left["copy"] < right["copy"] and left["run"] < right["run"]
              for left, right in zip(rows, rows[1:])), api)
    check(trace["devices"] == (1 if api == "vulkan" else 0) and "01" in "".join(trace["visible"]), api)
    check(set(trace["modules"]) == {"GPUBackendTester.exe", "CefWebView.dll", "Scripting.Managed.dll",
                                   "VulkanRenderBackend.dll" if api == "vulkan" else "D3D12RenderBackend.dll"}, api)
    check(all(row["presentMs"] <= 16.667 for row in trace["timings"]), api)
for name, doc in (("acceptance", summary), ("resize", resize), ("verification", proof)):
    (evidence / (name + ".json")).write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", "utf8")
print("Verified 19 panel cases, 20 graph cases and 18 resize deliveries.")
