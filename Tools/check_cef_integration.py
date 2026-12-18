"""Run the editor's real CEF and GPU tests, including expected failures. Run from the repo root."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess


FAULTS = {
    "stale-frame": ("E_CEF_FRAME_FAILURE_RED", r"callback_#(\d+):.*E_CEF_STALE_FRAME.*barcode_rows_differ"),
    "fail-frame": ("E_CEF_FRAME_FAILURE_RED", r"callback_#45:.*E_CEF_INJECTED_COPY"),
    "close-pending": ("E_CEF_EARLY_CLOSE_RED", r"E_CEF_EARLY_CLOSE:.*confirmed_OnBeforeClose"),
    "no-cef-init": ("E_CEF_GATE_NO_INIT_RED", "E_CEF_GATE_NO_INIT"),
    "no-vulkan-ext": ("E_CEF_GATE_NO_VULKAN_EXT_RED", "cef_external_memory=0.*E_CEF_NO_EXTERNAL_MEMORY.*VK_KHR_external_memory_win32"),
    "snapshot-fallback": ("E_CEF_GATE_SNAPSHOT_RED", "cef_fallback=1"),
    "no-view-follow": ("E_CEFWEBPANEL_VIEW_MATCH", "E_CEFWEBPANEL_VIEW_MATCH"),
}


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def run_case(binary, folder, api, case):
    folder.mkdir()
    test = "TestEditorImGuiShell" if case == "shell" else "TestCefWebPanel"
    env = {k: v for k, v in os.environ.items() if not k.startswith(("CASCADED_", "TRACY_"))}
    if case in FAULTS:
        env["CASCADED_CEF_GATE"] = case
    status = folder / "status.json"
    with (folder / "host.log").open("wb") as log:
        proc = subprocess.run([binary, "--backend", api, "--test", test, "--headless", "10",
                               "--report", status], cwd=folder, env=env, timeout=180,
                              stdout=log, stderr=subprocess.STDOUT)
    report, = json.loads(status.read_text("utf-8-sig"))
    require(report["name"] == test and proc.returncode == report["exit_code"], report)
    files = folder / "test_output"
    logs = "\n".join(p.read_text("utf8", errors="replace") for p in folder.rglob("*.log"))
    issue = re.search(r"VK_ERROR_EXTENSION_NOT_PRESENT|VUID-[A-Za-z0-9_-]+|Pointer Pool Is Not Released|D3D12 ERROR:|Validation Error:", logs)
    require(not issue, issue and issue.group())
    if case in FAULTS:
        code, signature = FAULTS[case]
        error = report.get("error", "")
        require(proc.returncode == 1 and report["status"] == "fail"
                and error.startswith(code + ":") and re.search(signature, error), report)
        if case in ("fail-frame", "stale-frame"):
            number = int(re.search(r"callback_#(\d+):", error)[1])
            require(number >= 45 and f"callback #{number}:" in logs, report)
            return {"expected_failure": code, "error": error, "callback": number}
        if case == "close-pending":
            require("OnBeforeClose browser_id=" in logs, "missing OnBeforeClose")
        return {"expected_failure": code}
    require(proc.returncode == 0 and report["status"] == "pass", report)
    readings = (files / (test + "_editor.txt")).read_text("utf-8-sig")
    metrics = {}
    for key in ("cef_frame_count", "cef_callback_count", "cef_cpu_paint_count", "cef_fallback",
                "cef_browser_closed", "cef_closed", "shell_shutdown", "shell_asset_display", "cef_p95_us"):
        values = [int(x) for x in re.findall(r"^" + key + r"=(-?\d+)$", readings, re.M)]
        require(values, "missing " + key)
        metrics[key] = max(values) if key in ("shell_asset_display", "cef_cpu_paint_count", "cef_fallback") else values[-1]
    require(metrics["cef_callback_count"] == metrics["cef_frame_count"] > 0
            and metrics["cef_cpu_paint_count"] == metrics["cef_fallback"] == 0
            and all(metrics[k] == 1 for k in ("cef_browser_closed", "cef_closed", "shell_shutdown", "shell_asset_display")),
            metrics)
    adapters = re.findall("CEF descriptor device create adapter=([0-9]+)", logs)
    require((not adapters if api == "d3d12" else adapters and len(set(adapters)) == len(adapters)), adapters)
    metrics["descriptor_device_attempts"] = len(adapters)
    if case == "live":
        require("CEF verified 120 consecutive source/target rows" in logs and metrics["cef_frame_count"] >= 120
                and "120 个回调帧读回" in logs and "CefShutdown 后取点通过" in logs, "missing copy/lifecycle evidence")
        metrics["verified_consecutive_rows_min"] = 120
    return metrics


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("out/build/x64-relWithDebugInfo"))
    parser.add_argument("--output", type=Path, required=True, help="Fresh output directory under the repo")
    args = parser.parse_args()
    binary = args.build.resolve() / "bin" / "GPUBackendTester.exe"
    output = args.output.resolve()
    output.mkdir(parents=True)
    result = {"modules": {name: hashlib.sha256((binary.parent / name).read_bytes()).hexdigest()
                          for name in (binary.name, "CefWebView.dll", "Scripting.Managed.dll",
                                       "D3D12RenderBackend.dll", "VulkanRenderBackend.dll")}, "cases": {}}
    success = True
    for case in ("live", "stale-frame", "fail-frame", "close-pending", "shell", "no-cef-init",
                 "no-vulkan-ext", "snapshot-fallback", "no-view-follow"):
        for api in ("d3d12", "vulkan"):
            if case == "no-vulkan-ext" and api != "vulkan":
                continue
            key = api + "-" + case
            try:
                entry = run_case(binary, output / key, api, case)
            except (OSError, ValueError, subprocess.TimeoutExpired, KeyError) as exc:
                success = False
                entry = {"failure": str(exc)}
            print(key, entry, flush=True)
            result["cases"][key] = entry
            (output / "summary.json").write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", "utf8")
    for name, digest in result["modules"].items():
        require(hashlib.sha256((binary.parent / name).read_bytes()).hexdigest() == digest, name + " changed")
    return 0 if success else 1


if __name__ == "__main__":
    raise SystemExit(main())
