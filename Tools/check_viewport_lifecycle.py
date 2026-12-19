"""Run the game and editor ownership checks against independent project assemblies."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "Test/Fixtures/ViewportGraphLifecycle"
BACKENDS = ("vulkan", "d3d12")
CASES = ("explicit-offscreen", "automatic-offscreen", "explicit-window", "automatic-window", "editor")


def editor_project(project):
    game = project / "Scripting/Game"
    game.mkdir(parents=True)
    sample = ROOT / "Samples/TwoPass2D"
    shutil.copyfile(sample / "Scripting/Game/Cascaded.Game.csproj", game / "Cascaded.Game.csproj")
    content = project / "CAResources"
    shutil.copytree(sample / "CAResources/Shaders", content / "Shaders")
    shutil.copyfile(FIXTURE / "Lifecycle.cs", content / "Game.cs")
    (content / "Level.scene").write_text(json.dumps({
        "formatVersion": 1, "scene": {"name": "Viewport", "entities": []}
    }), encoding="utf8")


def verify(case, text):
    if re.search(r"VUID-|D3D12 ERROR|Validation Error:", text):
        raise ValueError("graphics validation error")
    if case == "editor":
        # TestEditorAgentControl verifies the live preview and game graph,
        # switches scripts, rejects a duplicate factory and removes rendering.
        for marker in ("viewport-observed cross-rejected", "Other viewport rejected",
                       "viewport-disposed Preview", "viewport-disposed Game",
                       "viewport-reload rejected-old-color", "viewport-retired liveBorrowed=0"):
            if marker not in text:
                raise ValueError("missing lifecycle marker: " + marker)
        # The initial empty registry can also report zero. Check the retired
        # preview specifically and verify the active registry is gone at exit.
        after = text.split("viewport-disposed Preview", 1)[1]
        counts = re.findall(r"viewport-retired liveBorrowed=(\d+)", after)
        if not counts or counts[0] != "0" or counts[-1] != "0":
            raise ValueError(f"borrowed graphs survived retirement: {counts}")
        # File system notifications can skip version numbers. Check the actual
        # pending version against the one that drew red and survived rollback.
        pending = re.search(r"\[viewport-script\] pending renderer generation .*?"
                            r"当前版本 (\d+) 版本 (\d+) 已编译，停止试玩后生效", text)
        if not pending or int(pending[1]) >= int(pending[2]):
            raise ValueError("missing newer renderer pending at play stop")
        old, new = pending.groups()
        for phase, status in (("baseline renderer", f"当前版本 {old} 已生效"),
                              ("red renderer activation", f"当前版本 {new} 已生效"),
                              ("registration rollback", rf"当前版本 {new} 版本 \d+ 加载失败")):
            if not re.search(rf"\[viewport-script\] {phase} .*?{status}", text):
                raise ValueError(f"missing renderer status during {phase}: {status}")
        return
    rows = re.findall(r"\[viewport-lifecycle\] action=([\w-]+) observed=([\w-]+) "
                      r"execution=(\d+) present=(\d+) size=(\d+x\d+) pixels=(blue|black)", text)
    if case.startswith("explicit"):
        expected = ["explicit"]
    else:
        if "viewport-return-guard passed" not in text:
            raise ValueError("missing pre-submission borrow revocation check")
        for marker in ("viewport-typed-upload activeWrites=1 expiredWrites=0",
                       "viewport-rejected expired-typed-upload: Expired viewport graph or color",
                       "viewport-rejected expired-upload: Expired viewport graph or color"):
            if marker not in text:
                raise ValueError(f"missing upload lifetime check {marker}")
        expected = ["draw", "multi", "skip", "partial", "empty", "unwritten", "discard", "draw",
                    "expired-color-rejected", "cached-pass-rejected", "expired-graph-rejected",
                    "expired-upload-rejected", "expired-execute-rejected", "nested-rejected", "owned-capture-rejected",
                    "fields-rejected", "fields-rast-rejected", "dispose-rejected", "dispose-device-rejected",
                    "expired-device-rejected", "present-rejected", "caught-present-rejected",
                    "execute-rejected", "clear-rejected", "mix-rejected", "owned-1",
                    "caught-expired-rejected",
                    "resized-rejected" if case.endswith("offscreen") else "parameter-rejected",
                    "owned-2", "draw"]
    if [row[1] for row in rows] != expected:
        raise ValueError(f"incomplete action sequence: {rows}")
    for action, observed, executed, presented, size, pixels in rows:
        good = action in {"draw", "owned", "multi"}
        if (int(executed) != int(good) or int(presented) != int(case.endswith("window"))
                or pixels != ("blue" if good else "black")
                or (action == "resized" and size != "96x48")):
            raise ValueError(f"{observed}: inconsistent execution, presentation or pixels")


def run(build, results, backend, case):
    stem = results / f"{backend}-{case}"
    log, report = stem.with_suffix(".log"), stem.with_suffix(".json")
    report.unlink(missing_ok=True)
    assembly = (build / "render-fixtures/ViewportGraphLifecycle/GameScripts.dll").resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="lifecycle-", dir=results) as work:
        project = Path(work)
        env = {k: v for k, v in os.environ.items() if not k.startswith("CASCADED_")}
        test = "TestViewportGraphLifecycle"
        if case == "editor":
            editor_project(project)
            test = "TestEditorAgentControl"
            env.update(CASCADED_GAME_ASSEMBLY=str(assembly), CASCADED_EDITOR_PROJECT_ROOT=work,
                       CASCADED_SHADER_EDITOR_CASE="viewport-2d", CASCADED_VIEWPORT_RELOAD="1")
        else:
            # The tester selects the fixture next to its own binary, with a
            # private shader output directory. The assembly loads before Tick.
            env["CASCADED_VIEWPORT_LEGACY"] = "1" if case.startswith("explicit") else "0"
        cmd = [build / "bin/GPUBackendTester.exe", "--backend", backend, "--test", test,
               "--headless", "3", "--report", report]
        if case.endswith("offscreen"):
            cmd += ["--suite", "quiet"]
        with log.open("wb") as output:
            child = subprocess.run(cmd, cwd=project, env=env, stdout=output,
                                   stderr=subprocess.STDOUT, timeout=300)
        with log.open("ab") as output:
            for suffix in (".log", "_validation.log"):
                path = project / "test_output" / (test + suffix)
                if path.exists():
                    output.write(b"\n" + path.read_bytes())
        status = json.loads(report.read_text("utf-8-sig")) if report.exists() else []
        if child.returncode or [(r["name"], r["status"]) for r in status] != [(test, "pass")]:
            raise RuntimeError(f"exit={child.returncode} report={status}")
        verify(case, log.read_text(encoding="utf8", errors="replace"))
        print(f"PASS {backend} {case} {log}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=BACKENDS)
    parser.add_argument("--case", choices=CASES, action="append")
    parser.add_argument("--build", "--build-dir", type=Path, default=ROOT / "out/build/x64-debug")
    parser.add_argument("--results", type=Path, default=ROOT / "tmp/viewport-lifecycle")
    args = parser.parse_args()
    results = args.results.resolve()
    results.mkdir(exist_ok=True, parents=True)
    failures = 0
    for backend in ([args.backend] if args.backend else BACKENDS):
        for case in args.case or CASES:
            try:
                run(args.build.resolve(), results, backend, case)
            except (RuntimeError, ValueError, OSError, subprocess.TimeoutExpired) as exc:
                print(f"FAIL {backend} {case}: {exc} (see {results / f'{backend}-{case}.log'})", flush=True)
                failures += 1
    return int(failures != 0)


if __name__ == "__main__":
    raise SystemExit(main())
