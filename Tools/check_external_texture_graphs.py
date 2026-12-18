"""Run the native, browser-independent transfer checks from the repository root."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess


def run(binary, root, api, name, inject=None, debug=False):
    folder = root / (api + "-" + name + ("-" + inject if inject else ""))
    folder.mkdir()
    env = {k: v for k, v in os.environ.items() if not k.startswith(("CASCADED_", "TRACY_"))}
    if inject:
        env["CASCADED_TEST_FAIL_EXTERNAL_COPY"] = "wait" if inject == "wait" else "1"
    report = folder / "status.json"
    args = [binary, "--backend", api, "--test", name, "--headless", "1", "--report", report]
    with (folder / "host.log").open("wb") as out:
        process = subprocess.run(args, cwd=folder, env=env, timeout=120, stdout=out, stderr=subprocess.STDOUT)
    logs = "\n".join(p.read_text("utf8", errors="replace") for p in folder.rglob("*.log"))
    issue = re.search(r"VK_ERROR_EXTENSION_NOT_PRESENT|VUID-[A-Za-z0-9_-]+|Pointer Pool Is Not Released|D3D12 ERROR:|Validation Error:", logs)
    if issue:
        raise RuntimeError((folder, issue.group()))
    case, = json.loads(report.read_text("utf-8-sig"))
    if process.returncode != 0 or case["name"] != name or case["exit_code"] or case["status"] != "pass":
        raise RuntimeError((folder, process.returncode, case))
    lines = [line for line in logs.splitlines() if "[external-texture]" in line]
    if name == "TestExternalTextureTransfer":
        if "Try Dynamic Add Module [CefWebView]" in logs or "cef_webview::ICefPanel" in logs:
            raise RuntimeError((folder, "browser module registered"))
        expected = ["browser modules absent", "actual width mismatch", "actual format mismatch",
                    "missing transfer destination usage", "pixels, scoped borrows, and graph ordering verified"]
        if debug:
            expected += ["prior reader gate=1", "independent gate still held=1"]
        if inject:
            expected += ["fresh borrow after"]
        if not all(any(marker in line for line in lines) for marker in expected):
            raise RuntimeError((folder, expected, lines))
    print(folder.name, "passed", flush=True)
    return dict(report=case, details=lines)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--debug-faults", action="store_true", help="use Debug build and require both queue gates")
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    debug = options.debug_faults
    binary = Path("out/build", "x64-debug" if debug else "x64-relWithDebugInfo", "bin/GPUBackendTester.exe").resolve()
    root = options.output.resolve()
    root.mkdir(parents=True)
    results = {"modules": {path.name: hashlib.sha256(path.read_bytes()).hexdigest()
                           for path in (binary, *binary.parent.glob("*RenderBackend*.dll"))}}
    for api in ("vulkan", "d3d12"):
        results[api] = {name: run(binary, root, api, name, debug=debug) for name in (
            "TestExternalTextureTransfer", "TestGraphTransfers", "TestDeferredGraphQueues", "TestOrdinaryGraphRetirement")}
        if debug:
            for fault in ("partial", "wait"):
                results[api][fault] = run(binary, root, api, "TestExternalTextureTransfer", fault, True)
    for name, digest in results["modules"].items():
        if hashlib.sha256((binary.parent / name).read_bytes()).hexdigest() != digest:
            raise RuntimeError(name + " changed during test")
    (root / "result.json").write_text(json.dumps(results, indent=2) + "\n", "utf8")
