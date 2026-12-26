"""Run real swapchain captures in isolated processes, preserving both successful and rejected evidence."""
import argparse
import re
from pathlib import Path

import gpu_sync as gs
from gpu_sync import require


TEST = "TestBackbufferReadback"
SWITCH = "CASCADED_READBACK_FORCE_NO_BB_TRANSFER"


def verify(folder, cfg, reject, negative):
    if negative:
        rows = gs.regression.read_report(folder / "report.json")
        require(cfg["exit"] == 1 and len(rows) == 1 and rows[0]["name"] == TEST and
                rows[0]["status"] == "fail" and rows[0]["exit_code"] == 1 and
                rows[0].get("error") == "backbuffer token expectation mismatch", "wrong failure")
        data = (folder / "test_output" / (TEST + ".log")).read_text("utf8")
    else:
        data, _ = gs.inspect(folder, cfg)
    for path in folder.rglob("*.log"):
        require(not re.search(r"D3D12 (?:ERROR|CORRUPTION)|DEVICE_(?:LOST|HUNG|REMOVED)|AccessViolationException|"
                              r"Validation Error:|VUID-[A-Za-z0-9_-]+", path.read_text("utf8", errors="replace"), re.I),
                f"validation failure {path}")
    data += (folder / "stderr.log").read_text("utf8", errors="replace")

    def count(text, n=1):
        require(data.count(text) == n, f"{folder.name}: expected {n} occurrences of {text!r}")

    reports = re.findall(r"\[bb\] format=(\d+) invalid=(\d+) bytes=(\d+) token=(pending|null)", data)
    require(len(reports) == 1, "missing or duplicate window request")
    fmt, invalid, size, token = reports[0]
    require(fmt != invalid and int(size) > 0 and token == ("null" if reject else "pending"), "token/format")
    require(len(re.findall(r"\[bb\] submitted=[1-9]\d* present=1/1", data)) == 1, "present")
    count("[bb] ready offscreen=0,0,255,255")
    count("[bb] ready window=255,0,0,255", int(not reject))
    count("[bb] rejected destination unchanged", int(reject))
    source = "simulation" if reject else "swapchain"
    if cfg["api"] == "vulkan":
        count(f"Readback(backbuffer) TRANSFER_SRC selected=1 effective={int(not reject)} source={source}")
        reason = "缺少 TRANSFER_SRC 用法"
        copy = "copyImageToBuffer"
    else:
        effective = invalid if reject else fmt
        count(f"Readback(backbuffer) format={fmt} effective={effective} bytes={0 if reject else size} source={source}")
        reason = f"格式 {invalid} 不支持紧凑回读"
        copy = "CopyTextureRegion"
    count("Readback(backbuffer) 被拒绝", int(reject))
    count(f"Readback(backbuffer) 被拒绝：{reason} source=simulation", int(reject))
    count("backbuffer 呈现前捕获失败", 0)
    for evidence in ("已登记 backbuffer 呈现前捕获", f"backbuffer {copy} recorded", "backbuffer 呈现前捕获完成"):
        count(evidence, int(not reject))


def run(exe, folder, api, value, reject, negative=False):
    expected = "reject" if reject != negative else "accept"
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="0", CASCADED_GS_TRACE="0",
               CASCADED_TEST_EXPECT_BACKBUFFER=expected)
    if value is not None:
        env[SWITCH] = value
    command = [str(exe), "--backend", api, "--test", TEST, "--headless", "1", "--report", str(folder / "report.json")]
    cfg = dict(args=command, api=api, test=TEST, env=env, exit=None, timeout=90, limit=gs.LIMIT,
               expected_rejection=reject, negative=negative)
    meta = folder.with_suffix(".json")
    require(not folder.exists() and not meta.exists(), "existing results")
    gs.write(meta, cfg)
    try:
        with gs.memory.child_config(env):
            gs.regression.execute(command, folder, cfg["timeout"], gs.LIMIT, quiet=True)
        cfg["exit"] = 0
    except RuntimeError as error:
        match = re.match(r"process exit (\d+);", str(error))
        if match:
            cfg["exit"] = int(match[1])
        cfg["error"] = str(error)
        if not negative or cfg["exit"] != 1:
            raise
    finally:
        gs.write(meta, cfg)
    verify(folder, cfg, reject, negative)
    print(folder.name, "exit", cfg["exit"], "mismatch detected" if negative else "verified", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--debug", type=Path, default=gs.ROOT / "out/build/x64-debug/bin/GPUBackendTester.exe")
    parser.add_argument("--release", type=Path, default=gs.EXE)
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    for config, binary in (("Debug", args.debug), ("RelWithDebInfo", args.release)):
        exe = binary.resolve()
        folder = root / config
        gs.manifest(folder, exe)
        manifest = gs.read(folder / "build.json")
        require("CMAKE_BUILD_TYPE:STRING=" + config in manifest["config"], "build configuration mismatch")
        debug = config == "Debug"
        for name in ("D3D12RenderBackend.dll", "VulkanRenderBackend.dll"):
            require((SWITCH.encode() in exe.with_name(name).read_bytes()) == debug, name + " switch isolation")
        cases = [(None, False), ("1", debug)]
        if debug:
            cases.extend([("0", False), ("01", False), ("1x", False)])
        for api in gs.APIS:
            for value, reject in cases:
                run(exe, folder / f"{api}-{value or 'unset'}", api, value, reject)
            run(exe, folder / f"{api}-mismatch", api, "1", debug, negative=True)


if __name__ == "__main__":
    main()
