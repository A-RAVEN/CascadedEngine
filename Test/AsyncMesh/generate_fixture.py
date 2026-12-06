"""Export the disk mesh and independent AssetDatabase.Load observations of TestCSharpAssets."""
from pathlib import Path
import json
import os
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
output = Path(__file__).resolve().parent / "fixtures"
tester = root / "out/build/x64-debug/bin/GPUBackendTester.exe"
with tempfile.TemporaryDirectory(prefix="async-mesh-fixture-") as directory:
    probe = Path(directory)
    report = probe / "report.json"
    subprocess.run([str(tester), "--test", "TestCSharpAssets", "--backend", "vulkan",
                    "--headless", "10", "--report", str(report)], cwd=root, timeout=90,
                   env={**os.environ, "CASCADED_ASYNC_MESH_FIXTURE": directory}, check=True)
    results = json.loads(report.read_text(encoding="utf-8-sig"))
    if [(row["name"], row["status"]) for row in results] != [("TestCSharpAssets", "pass")]:
        raise RuntimeError(f"Managed fixture failed: {results}")
    fields = dict(line.split("=", 1) for line in (probe / "readings.txt").read_text(
        encoding="utf-8").splitlines() if "=" in line)
    mesh = (probe / "triangle.mesh").read_bytes()
keys = ("load_vertex_count", "load_index_count", "load_vertex_hex", "load_index_hex")
expected = "\n".join(fields[k] for k in keys) + "\n"
output.mkdir(exist_ok=True)
(output / "triangle.mesh").write_bytes(mesh)
(output / "truncated.mesh").write_bytes(mesh[:-1])
(output / "expected.txt").write_text(expected, encoding="ascii")
