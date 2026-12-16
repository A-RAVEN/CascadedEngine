"""In-process cross-check. Run from the repository root after the isolated version comparison."""
import gzip
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile

root = Path.cwd()
out = Path(__file__).parent.resolve()
sys.path.insert(0, str(root / "Tools"))
import check_generated_graph as graph
import compare_execution_workloads as compare

work = root / "tmp/thread-review/handle-comparison"
build = root / "out/build/x64-relWithDebugInfo"

timing = """
    private static void Time(string kind, string id, Action<GPUGraph> current, Action<GPUGraph> baseline)
    {
        const int count = 256;
        bool aa = Environment.GetEnvironmentVariable("NAME_COMPARISON") == "array";
        int first = Environment.GetEnvironmentVariable("CASCADED_MEASURE_HANDLE_NAMES") == "reverse" ? 1 : 0;
        var samples = new[] { new long[64], new long[64] };
        for (int i = -16; i < samples[0].Length; ++i)
        {
            for (int step = 0; step < 2; ++step)
            {
                int side = (i + step + first) & 1;
                Action<GPUGraph> record = aa || side == 0 ? baseline : current;
                using var graph = GPUGraph.Create();
                long start = Stopwatch.GetTimestamp();
                for (int j = 0; j < count; ++j) record(graph);
                long ticks = Stopwatch.GetTimestamp() - start;
                if (i >= 0) samples[side][i] = ticks * 1_000_000_000L / Stopwatch.Frequency;
            }
        }
        for (int side = 0; side < 2; ++side)
            EngineLog.Write($"[paired] {kind}-{id} {side} {string.Join(',', samples[side])}");
    }
}
"""


def prepare(dest):
    with tempfile.TemporaryDirectory(dir=work) as d:
        folder = Path(d)
        source = folder / "source"
        shutil.copytree(root / "Scripting/Managed", source, ignore=shutil.ignore_patterns("bin", "obj"))
        bindings = folder / "bindings"
        bindings.mkdir()
        for p in (build / "codegen/bindings").glob("*.Bindings.cs"):
            shutil.copyfile(p, bindings / p.name)
        name = "graphics_backend__GPUGraph.Bindings.cs"
        old = (work / "models" / name).read_text("utf8")
        new = (bindings / name).read_text("utf8")
        # Keep the original public and internal wrappers. Both use the same native slots.
        original = re.findall(r"^        public (?:static void|GPUGraph) ScheduleData\([^\n]+ReadOnlySpan<byte>[^\n]+\n"
                              r"        \{\n.*?^        \}", old, re.M | re.S)
        assert len(original) == 4
        for method in original:
            extra = method.replace(" ScheduleData(", " ScheduleDataArray(").replace(
                "GPUGraphCalls.ScheduleData(", "GPUGraphCalls.ScheduleDataArray(")
            signature = method.splitlines()[0]
            assert new.count(signature) == 1
            new = new.replace(signature, extra + "\n" + signature)
        (bindings / name).write_text(new, encoding="utf8")
        file = source / "GraphBuilderProbe.Names.cs"
        text = file.read_text("utf8").split("    private static void Time(")[0]
        for handle in ("buffer", "image"):
            call = f"graph => graph.ScheduleData({handle}, data.AsSpan(), 0)"
            needle = f'Time("{handle}", id, {call}'
            assert text.count(needle) == 1
            text = text.replace(needle, needle + ", " + call.replace("ScheduleData(", "ScheduleDataArray("))
        file.write_text(text + timing, encoding="utf8")
        subprocess.run(["dotnet", "build", source / "Scripting.Managed.csproj", "-o", folder / "output",
                        "-c", "Release", "-v:q", "-p:NuGetAudit=false", f"-p:CascadedBindingDir={bindings}"],
                       check=True)
        shutil.copytree(work / "bounded", dest, dirs_exist_ok=True)
        shutil.copyfile(folder / "output/Scripting.Managed.dll", dest / "bin/Scripting.Managed.dll")


def main():
    dest = work / "paired"
    prepare(dest)
    plan = json.loads((out.parent / "plan.json").read_text("utf8"))
    plan.update(title="同一线程交替录制资源句柄", groups=plan["groups"][:2])
    plan["files"] = [str((dest / "bin" / n).relative_to(root).as_posix())
                     for n in ["Scripting.Managed.dll", "GPUBackendTester.exe", "CSharpHost.dll"]]
    data = dict(plan=plan, files=compare.fingerprint(plan["files"]), system=platform.platform(),
                base=subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip(), runs=[])
    for api, group in zip(graph.BACKENDS, plan["groups"], strict=True):
        del group["cmd"]
        runs = []
        for version in group["variants"]:
            for pair in range(5):
                os.environ.update(CASCADED_MEASURE_HANDLE_NAMES="reverse" if pair % 2 else "1",
                                  DOTNET_TieredCompilation="0", NAME_COMPARISON=version)
                graph.run(api, dest, dest, False)
                text = (dest / f"combined-{api}.log").read_text("utf8")
                checksum = "/".join(re.findall(r"origin=generated.*?rgba_hash=(\d+)", text))
                for side in ([1, 0] if pair % 2 else [0, 1]):
                    actual = version if side else "array"
                    rows = []
                    for case, timings in re.findall(r"\[paired\] ([\w-]+) " + str(side) + r" ([\d,]+)", text):
                        samples = list(map(int, timings.split(",")))
                        assert len(samples) == 64 and all(samples)
                        rows.append(dict(case=case, n=256, variant=actual, workers=0, participants=1,
                                         checks=dict(verified=True), checksum=checksum, metrics=dict(total_ns=samples)))
                    compare.index_run(group, rows, actual)
                    runs.append([version, pair, side, actual, rows])
        data["runs"].append(runs)
    assert data["files"] == compare.fingerprint(plan["files"])
    (out / "plan.json").write_text(json.dumps(plan, indent=2, ensure_ascii=False) + "\n", encoding="utf8")
    (out / "samples.json.gz").write_bytes(gzip.compress(json.dumps(data, allow_nan=False).encode(), mtime=0))
    (out / "report.html").write_text(compare.render(data, (out / "intro.html").read_text("utf8")), encoding="utf8")


if __name__ == "__main__":
    main()
