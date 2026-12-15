"""Exercise graph submission outside timed runs. Vulkan requires the SDK validation layer."""
import argparse
import os
from pathlib import Path
import re

from check_viewport_graphs import BACKENDS, ROOT, run


def verify(build, output, api):
    output.mkdir(exist_ok=True, parents=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("CASCADED_")}
    env["CASCADED_VERIFY_FRAME_UPLOADS"] = "1"
    if api == "vulkan":
        (output / "vk_layer_settings.txt").write_text(
            "khronos_validation.validate_sync = true\n"
            "khronos_validation.debug_action = VK_DBG_LAYER_ACTION_LOG_MSG\n"
            "khronos_validation.log_filename = stdout\n"
            "khronos_validation.report_flags = error,warn,info\n", encoding="utf8")
        env.update(VK_INSTANCE_LAYERS="VK_LAYER_KHRONOS_validation", VK_LAYER_SETTINGS_PATH=str(output),
                   CASCADED_VERIFY_MERGED_BATCHES="1")
    for case in ("TestComputeBuffer", "TestGPUTiming", "TestDoublePass", "TestTriangleWithImageBuffer",
                 "TestTriangleWithConstantColor"):
        quiet = case != "TestGPUTiming"
        log = run(build / "bin/GPUBackendTester.exe", output, f"{api}-{case}", api, case, env,
                  quiet=quiet, frames=24, capture_frame=22 if quiet else None)
        if api == "vulkan" and "VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT" not in log:
            raise ValueError(f"{case}: Vulkan synchronization validation not confirmed")
        if case == "TestComputeBuffer":
            if "[frame-reuse] verified 105 uploads" not in log:
                raise ValueError("missing upload results")
            if api == "d3d12" and "[frame-reuse] queue dependencies " not in log:
                raise ValueError("missing cross-queue dependency count")
        if case == "TestDoublePass" and api == "vulkan":
            merged = re.findall(r"\[merged\] submits=1 waits=(\d+) aliases=[1-9]\d* deferred=(\d+)", log)
            if len(merged) != 8 or any(int(w) + int(d) != 1 for w, d in merged):
                raise ValueError("incomplete alias chain regression")
        print("PASS", api, case, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=BACKENDS)
    parser.add_argument("--build", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo")
    parser.add_argument("--output", type=Path, default=ROOT / "tmp/frame-submission")
    args = parser.parse_args()
    for backend in ([args.backend] if args.backend else BACKENDS):
        verify(args.build.resolve(), args.output.resolve(), backend)
