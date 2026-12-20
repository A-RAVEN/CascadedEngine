"""Validate v1 and v2 projects with real Slang modules, .NET 8 and MSVC."""
import argparse
from html import unescape
import json
from pathlib import Path
import shutil
import sys
import tempfile

from check_shader_compatibility import COMPATIBLE, scene_variants, write_scene
from check_joint_shaders import exercise_joint
from check_shader_layouts import MODULE, PROBE, ROOT, check
from check_shader_parameters import check_managed, check_translated, command
from check_typed_project import exercise_typed, check_managed as compile_cs, check_native as compile_cpp
from generate_shader_parameters import DEFAULT_BIN, owned, run


def handbook(project, binary):
    """Compile the literal examples with just the module and manifest shown on the page."""
    page = (ROOT / "docs/design.html").read_text(encoding="utf8")

    def example(language):
        marker = f'<code id="typed-example-{language}">'
        check(page.count(marker) == 1, marker)
        return unescape(page.split(marker)[1].split("</code>")[0])

    shader = project / "Shaders/Test/Probe.slang"
    shader.parent.mkdir(parents=True)
    shader.write_text(example("slang"), encoding="utf8")
    manifest = project / "ShaderParameters.json"
    manifest.write_text(example("manifest"), encoding="utf8")
    run(manifest, binary)
    compile_cs(project, binary, False, example("cs"))
    compile_cpp(project, binary, example("cpp"), negative=False)
    print("PASS handbook ShaderParameters manifest, Slang, C# and C++")


def snapshot(path):
    return (path.read_bytes(), path.stat().st_mtime_ns) if path.exists() else None


def exercise(base, binary):
    project = base / "project with spaces"
    content = project / "Content"
    manifest = project / "ShaderParameters.json"
    output = content / "Game/Library.g.cs"
    write_scene(content, scene_variants())
    for name in (COMPATIBLE, "Shaders/LayoutProbe.slang"):
        shutil.copyfile(PROBE / name, content / name)
    a = {"module": MODULE, "class": "SceneColor"}
    b = {"module": COMPATIBLE, "class": "Compatible"}
    config = {"version": 1, "root": "Content", "namespace": "Checks",
              "output": "Game/Library.g.cs", "shaders": [a, b]}
    tool = [sys.executable, "-B", ROOT / "Tools/generate_shader_parameters.py",
            manifest, "--bin", binary]
    verify = [*tool, "--check"]

    def save(data):
        manifest.write_text(json.dumps(data), encoding="utf8")

    def reject(reason, data=None, args=tool):
        if data is not None:
            save(data)
        before = snapshot(output)
        message = command(args, base, False)
        check(reason in message, f"wrong failure for {reason}: {message[-800:]}")
        check(snapshot(output) == before, f"output changed after {reason}")

    reject("missing or stale", config, verify)
    check(not output.parent.exists(), "read-only mode created an output directory")
    command(tool, base)
    original = snapshot(output)
    source = original[0].decode("utf8")
    check(owned(source) and source.count("internal static class") == 2
          and str(base) not in source and base.as_posix() not in source, "bad aggregate")
    save(dict(config, shaders=[b, a]))
    command(tool, ROOT)
    command(verify, base)
    check(original == snapshot(output), "manifest order or working directory changed output")
    output.write_bytes(source.replace("\n", "\r\n").encode("utf8"))
    crlf = snapshot(output)
    command(verify, base)
    command(tool, base)
    check(snapshot(output) == crlf, "CRLF checkout was rewritten")
    check_managed(output.parent, binary / "Scripting.Managed.dll")

    for field, value, message in [
            ("version", True, "manifest version"), ("unknown", 0, "expected version"),
            ("nativeOutput", "Game/Library.g.h", "expected version"),
            ("namespace", "X..Y", "invalid identifier"), ("root", "..", "invalid relative"),
            ("output", "Game/Code.cs", "expected relative"), ("output", "/test.g.cs", "invalid relative"),
            ("output", "../outside.g.cs", "invalid relative"), ("output", "C:/x.g.cs", "invalid relative"),
            ("output", "a:b.g.cs", "invalid relative"), ("output", "CON.g.cs", "invalid relative"),
            ("output", "a\\b.g.cs", "invalid relative"), ("shaders", [], "nonempty"),
            ("shaders", [a, {**b, "class": "SceneColor"}], "duplicate class"),
            ("shaders", [a, {**a, "class": "Again"}], "duplicate module"),
            ("shaders", [dict(a, module="../SceneColor.slang")], "invalid relative"),
            ("shaders", [dict(a, module="missing.slang")], "missing module")]:
        reject(message, {**config, field: value})
    manifest.write_text('{"root":"Content","root":"."}', encoding="utf8")
    reject("duplicate JSON property")
    check(not (project / "outside.g.cs").exists(), "output escaped content directory")

    # The alphabetically last module fails after successful reflection of the first.
    (content / "Shaders/Broken.slang").write_text("invalid shader;\n", encoding="utf8")
    for name in ("Stride", "Create"):
        module = f"Shaders/{name}.slang"
        conflict = (PROBE / COMPATIBLE).read_text(encoding="utf8").replace("ProbeData", name)
        (content / module).write_text(conflict, encoding="utf8")
        reject(f"reserved record name {name}", dict(config, shaders=[a, dict(b, module=module)]))
    for module, message in [("Broken", "Broken.slang"), ("FieldDrift", "conflicting layout")]:
        last = {"module": f"Shaders/{module}.slang", "class": "ZLast"}
        reject(message, dict(config, shaders=[a, last]))
    probe = {"module": "Shaders/LayoutProbe.slang", "class": "LayoutProbe"}
    save(dict(config, shaders=[a, probe]))
    command(tool, base)
    command(verify, base)
    check_translated(output, binary, base / "translated")
    reject("conflicting layout for ProbeParameters", dict(config, shaders=[b, probe]))
    reject("conflicting member ProbeData", dict(config, shaders=[{**a, "class": "ProbeData"}, probe]))
    save(dict(config, version=2, shaders=[a, {"module": "Shaders/ColumnMajor.slang", "class": "Alternate"}]))
    command(tool, base)
    command(verify, base)
    drift = {"module": "Shaders/FieldDrift.slang", "class": "ZLast"}
    reject("conflicting layout", dict(config, version=2, shaders=[a, drift]))
    same = {"module": "Shaders/ColorOnly.slang", "class": "Alternate"}
    reject("missing or stale", dict(config, shaders=[a, same]), verify)
    command(tool, base)
    command(verify, base)
    check(b"class @Alternate" in output.read_bytes() and b"class @Compatible" not in output.read_bytes(),
          "replacement did not reflect the new module set")
    save(config)
    command(tool, base)
    check(snapshot(output)[0] == original[0], "different bytes after round trip")

    for text in ("// <auto-generated />\nclass Other {}\n", source + "// hand edit\n"):
        output.write_bytes(text.encode("utf8"))
        reject("refusing to replace", args=verify)
        reject("refusing to replace")
    old = [sys.executable, "-B", ROOT / "Tools/generate_mesh3d_parameters.py", "--bin", binary]
    reject("refusing to replace", args=[*old, "--output", output])
    alternate = base / "old target.g.cs"
    command([*old, "--output", alternate], base)
    command([*old, "--output", alternate, "--check"], base)
    check(alternate.read_text(encoding="utf8") ==
          (ROOT / "Samples/Mesh3D/CAResources/Game/SceneColor.g.cs").read_text(encoding="utf8"), "legacy command")
    print("PASS multi-module C# generation, stale checks, diagnostics, path guards and output preservation")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN)
    binary = parser.parse_args().bin.resolve()
    with tempfile.TemporaryDirectory(prefix="shader project ") as directory:
        exercise(Path(directory), binary)
        exercise_typed(Path(directory) / "typed project", binary)
        handbook(Path(directory) / "handbook", binary)
        exercise_joint(Path(directory) / "joint", binary)
