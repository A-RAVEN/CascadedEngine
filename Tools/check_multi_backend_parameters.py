"""Exercise both loaded renderers with native and managed recordings in each order."""
import argparse
import os
from pathlib import Path
import re

from check_viewport_graphs import BACKENDS, ROOT, run


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo")
    parser.add_argument("--results", type=Path, default=ROOT / "tmp/multi-backend")
    args = parser.parse_args()
    build = args.build.resolve()
    args.results.mkdir(parents=True, exist_ok=True)
    game = (build / "render-fixtures/GraphBuilders/GameScripts.dll").resolve(strict=True)
    env = dict(os.environ, CASCADED_EDITOR="0", CASCADED_GAME_ASSEMBLY=str(game), CASCADED_TEST_OFFSCREEN="1")
    for first in BACKENDS:
        log = run(build / "bin/GPUBackendTester.exe", args.results.resolve(), first, first,
                  "TestMultiBackendParameters", env, frames=10)
        second = "RenderBackend_D3D12" if first == "vulkan" else "RenderBackend_Vulkan"
        for outcome in ("prepare-failed unchanged", "stale winner="):
            if f"[dual-batch] second={second} {outcome}" not in log:
                raise RuntimeError(f"{first}: missing {second} {outcome}")
        if not re.search(r"\[dual-batch\] committed oldReads=[1-9]\d* newReads=[1-9]\d* controls=unchanged", log):
            raise RuntimeError(f"{first}: missing coherent group observations")
        for language in ("C++", "C#"):
            for phase in ("warm", "old-A", "new-B", "replay-A", "retry-B", "survive"):
                if f" {language} {phase} RenderBackend_" not in log:
                    raise RuntimeError(f"{first}: missing {language} {phase} in {args.results}")
        for owner in ("RenderBackend_Vulkan", "RenderBackend_D3D12"):
            if f"[outcome] {owner} managed accepted=1 empty=0" not in log:
                raise RuntimeError(f"{first}: missing per-call result for {owner}")
            if f"[dual-batch] {owner} preview=" not in log:
                raise RuntimeError(f"{first}: missing {owner} preview")
            for phase in ("batch-A", "batch-B", "batch-replay-A"):
                if f" C++ {phase} {owner} " not in log:
                    raise RuntimeError(f"{first}: missing {owner} {phase}")
            for check in ("typed-copy", "typed-borrow", "buffer-copy", "buffer-borrow",
                          "image-copy", "image-borrow", "attachment", "finalize"):
                if f"{owner} raw {check} local=complete foreign=validation submissions=0" not in log:
                    raise RuntimeError(f"{first}: missing {owner} raw {check}")
            if f"{owner} raw readbacks=matched foreign=null v2mesh camera local=ok foreign=rejected" not in log:
                raise RuntimeError(f"{first}: missing {owner} readback or v2mesh control")
        print(f"PASS first={first} native and managed, two owners, raw handles, legacy, reload, "
              "batch rollback, publication, replay and release")


if __name__ == "__main__":
    main()
