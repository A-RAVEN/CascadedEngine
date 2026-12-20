"""Exercise both loaded renderers with native and managed recordings in each order."""
import argparse
import os
from pathlib import Path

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
        for language in ("C++", "C#"):
            for phase in ("warm", "old-A", "new-B", "replay-A", "retry-B", "survive"):
                if f" {language} {phase} RenderBackend_" not in log:
                    raise RuntimeError(f"{first}: missing {language} {phase} in {args.results}")
        print(f"PASS first={first} native and managed, two owners, reload, rollback and release")


if __name__ == "__main__":
    main()
