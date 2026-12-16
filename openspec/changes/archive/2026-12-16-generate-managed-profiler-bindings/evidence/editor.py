"""Capture the existing live script reload acceptance test, with a bounded collector lifetime."""
from collections import Counter
import json
from pathlib import Path
import sys
from tempfile import mkdtemp

sys.path.insert(0, "Tools")
import check_tracy as tr


def verify(rows):
    tr.check_trace_identity(rows)
    counts = Counter(row[0] for row in rows["zones"])
    assert counts["Reload.Module"] == 15 and counts["Reload.Start"] == 13 and counts["Reload.Command"] == 6, counts
    assert all(row[1] == "ReloadProbe.cs" and row[2] > 0 and row[4] >= row[3] for row in rows["zones"])
    print(counts)


def collect():
    tools = Path("tmp/tracy/bin").resolve()
    assert all(tr.sha256(tools / name) == digest for name, digest in tr.TOOL_HASHES.items())
    exe = Path("out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe").resolve()
    output = Path("tmp/managed-profiler").resolve()
    output.mkdir(parents=True, exist_ok=True)
    folder = Path(mkdtemp(dir=output, prefix="reload-"))
    print(folder, flush=True)
    env = tr.base_env()
    env["CASCADED_RELOAD_ACCEPTANCE"] = "1"
    test = "TestEditorAgentControl"
    report = folder / "report.json"
    command = [exe, "--backend", "vulkan", "--test", test, "--headless", "3", "--report", report]
    _, trace = tr.linked_host(command, folder, env, tools, capture_seconds=100)
    case, = json.loads(report.read_text(encoding="utf8"))
    assert case["name"] == test and case["status"] == "pass"
    log = (folder / "test_output" / (test + ".log")).read_text(encoding="utf8", errors="replace")
    assert "retained document: 15,1,73,False,0" in log
    names = {"Reload.Start", "Reload.Module", "Reload.Command"}
    rows = tr.export_rows(tools, trace, names, "unused", {"Cascaded.Start"})
    verify(rows)
    (folder / "zones.json").write_text(json.dumps(rows, indent=2) + "\n", encoding="utf8")


if __name__ == "__main__":
    if "--collect" in sys.argv:
        collect()
    else:
        verify(json.loads(Path(__file__).with_name("zones.json").read_text(encoding="utf8")))
