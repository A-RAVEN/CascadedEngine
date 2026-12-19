"""Reflect both targets, compile and run generated parameters, and check rejection preserves output."""

import argparse
import copy
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from xml.sax.saxutils import escape

from check_shader_layouts import MODULE, PROBE, ROOT, SCENE, check, fields, reflect


GENERATOR = ROOT / "Tools/CodeGen/shader_parameters.py"
FIXTURE = ROOT / "Test/ShaderParameters/Program.cs"
TARGETS = ("spirv", "dxil")


def command(args, cwd, success=True):
    proc = subprocess.run(args, cwd=cwd, capture_output=True, timeout=90)
    message = (proc.stdout + proc.stderr).decode("utf8", "replace")
    check((proc.returncode == 0) == success, f"{args} exit={proc.returncode}\n{message[-4000:]}")
    return message


def reflect_pair(binary, folder, shader, output):
    output.mkdir()
    paths = tuple(output / f"{target}.json" for target in TARGETS)
    for target, path in zip(TARGETS, paths, strict=True):
        reflect(binary, target, folder, shader, path)
    return paths


def generate(layouts, class_name, output, success=True):
    spirv, dxil = layouts
    return command([sys.executable, "-B", GENERATOR, "--spirv", spirv, "--dxil", dxil,
                    "--namespace", "Checks", "--class-name", class_name, "--output", output], ROOT, success)


def deterministic_source(layouts, class_name, output):
    generate(layouts, class_name, output)
    before = output.read_bytes()
    generate(layouts, class_name, output)
    check(before and output.read_bytes() == before, f"{class_name}: rerun changed generated C#")
    check(str(ROOT).encode() not in before and ROOT.as_posix().encode() not in before,
          f"{class_name}: workspace path in generated C#")

    source = before.decode("utf8")
    check(re.search(r'\bShaderReference\s*\(\s*library\s*,\s*TypeName\b|\{\s*library\s*\}::|\blibrary\s*\+\s*"::"', source),
          f"{class_name}: native resource creation is missing the library-qualified type name")


def compatible_type(document):
    params = fields(document["layout"]["parameters"])
    resources = fields(params["probe"]["type"]["element"]["fields"])
    return resources["objects"]["type"]


def moved_field(document):
    buffer = compatible_type(document)
    element = buffer["element"]
    fields(element["fields"])["nested"]["offset"] = 64
    # This remains a valid layout. It has one additional padding slot before nested.
    element["size"] = element["stride"] = buffer["elementStride"] = 144


def changed_major(document):
    element = compatible_type(document)["element"]
    nested = fields(element["fields"])["nested"]["type"]
    fields(nested["fields"])["basis"]["type"]["major"] = "row"


def conflicting_names(document):
    element = compatible_type(document)["element"]
    nested = fields(element["fields"])["nested"]["type"]
    # These differ in Slang, but both would become Tint in the generated struct.
    fields(nested["fields"])["basis"]["name"] = "Tint"


def duplicate_name(document):
    element = compatible_type(document)["element"]
    fields(element["fields"])["nested"]["name"] = "samples"


def unsupported_scalar(document):
    element = compatible_type(document)["element"]
    fields(element["fields"])["samples"]["type"]["element"]["scalar"] = "float16"


def invalid_array(document):
    element = compatible_type(document)["element"]
    fields(element["fields"])["samples"]["type"]["length"] = 0


def multiple_bound_resources(document):
    params = fields(document["layout"]["parameters"])
    resources = fields(params["probe"]["type"]["element"]["fields"])
    resources["albedo"]["bindings"][0]["count"] = 2


def check_rejections(layouts, drift, output, scratch):
    scratch.mkdir()
    original = tuple(json.loads(path.read_bytes()) for path in layouts)
    previous = output.read_bytes()
    prior_paths = set(output.parent.iterdir())

    def rewrite(label, mutate, both=False):
        docs = copy.deepcopy(original)
        targets = range(2) if both else (1,)
        rewritten = list(layouts)
        for index in targets:
            mutate(docs[index])
            rewritten[index] = scratch / f"{label}-{TARGETS[index]}.json"
            rewritten[index].write_text(json.dumps(docs[index]), encoding="utf8")
        return rewritten

    def reject(label, pair, *diagnostic):
        message = generate(pair, "Compatible", output, success=False)
        check(all(part.casefold() in message.casefold() for part in diagnostic),
              f"{label}: diagnostic did not identify {diagnostic}\n{message[-2000:]}")
        check(output.read_bytes() == previous, f"{label}: rejection changed the prior C# file")
        check(set(output.parent.iterdir()) == prior_paths, f"{label}: rejection left additional outputs")

    reject("changed field offset", rewrite("offset", moved_field), "nested", "offset")
    reject("changed matrix major", rewrite("major", changed_major), "basis", "major")
    reject("stale layout key", rewrite("both-major", changed_major, both=True), "layoutKey", "fields")
    def legacy_texture(doc):
        block = fields(doc["layout"]["parameters"])["probe"]["type"]["element"]
        image = fields(block["fields"])["albedo"]["type"]
        del image["resultScalar"], image["resultColumns"]
    reject("untyped texture", rewrite("untyped", legacy_texture, both=True), "albedo", "re-export")
    for reserved in ("Stride", "Create"):
        def rename_record(doc):
            compatible_type(doc)["element"]["name"] = reserved
        reject(reserved, rewrite(reserved, rename_record, both=True), "reserved record name", reserved)
    def overlap(doc):
        field = next(n for n in doc["targetLayout"]["nodes"] if n["path"].endswith(".nested"))
        next(o for o in field["offsets"] if o["category"] == "byte")["index"] = 4

    # Both old layouts may be identical while one authoritative use is corrupt.
    reject("overlap in target layout", rewrite("overlap", overlap), "nested", "offset")
    for key, value in (("alignment", 0), ("alignment", None), ("matrixStride", 13)):
        def damage_axes(doc):
            axes = next(n for n in doc["targetLayout"]["nodes"] if n["path"].endswith(".axes"))
            if key == "matrixStride":
                check(axes[key] == 12, "Unexpected DXIL matrix pitch before mutation")
            axes[key] = value
        probe = tuple(json.loads(path.read_bytes()) for path in drift)
        damage_axes(probe[1])
        changed = scratch / f"bad-{key}-{value}.json"
        changed.write_text(json.dumps(probe[1]), encoding="utf8")
        reject(f"damaged {key}", (drift[0], changed), "axes", "alignment" if key == "alignment" else "stride")
    reject("version mismatch", rewrite("version", lambda doc: doc.update(version=2)))
    reject("different source modules", rewrite("module", lambda doc: doc.update(module="Shaders/Different.slang")))
    reject("duplicate targets", (layouts[0], layouts[0]))
    for key in (0, -1, 2**64, True, None):
        def bad_key(doc):
            doc["layout"]["parameters"][0]["type"]["layoutKey"] = key
        reject("invalid key", rewrite("layout-key", bad_key, both=True), "layoutKey")
    reject("missing target", (layouts[0], scratch / "absent.json"))
    broken = scratch / "broken.json"
    broken.write_text("{invalid json", encoding="utf8")
    reject("malformed JSON", (layouts[0], broken))
    reject("duplicate reflected field", rewrite("duplicate", duplicate_name, both=True))
    reject("generated identifier collision", rewrite("collision", conflicting_names, both=True))
    reject("unsupported scalar", rewrite("scalar", unsupported_scalar, both=True))
    reject("zero-length array", rewrite("array", invalid_array, both=True))
    reject("unsupported binding range", rewrite("resource-count", multiple_bound_resources, both=True), "albedo")
    def duplicate_slot(document):
        resources = document["layout"]["parameters"][0]["type"]["element"]["fields"]
        fields(resources)["albedo"]["bindings"][0]["slot"] = 0
    reject("overlapping resource slots", rewrite("slot", duplicate_slot), "albedo", "duplicate binding")
    fresh = output.parent / "Missing.g.cs"
    generate((layouts[0], broken), "Compatible", fresh, success=False)
    check(not fresh.exists() and set(output.parent.iterdir()) == prior_paths, "invalid input left new output")
    input_bytes = layouts[0].read_bytes()
    generate(layouts, "Compatible", layouts[0], success=False)
    check(layouts[0].read_bytes() == input_bytes, "generator overwrote its input layout")


def write_project(project, assembly):
    (project / "Checks.csproj").write_text(f"""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <OutputType>Exe</OutputType>
    <TargetFramework>net8.0</TargetFramework>
    <Nullable>enable</Nullable>
    <AllowUnsafeBlocks>true</AllowUnsafeBlocks>
    <PlatformTarget>x64</PlatformTarget>
  </PropertyGroup>
  <ItemGroup>
    <Reference Include="Scripting.Managed">
      <HintPath>{escape(str(assembly))}</HintPath>
      <Private>true</Private>
    </Reference>
  </ItemGroup>
</Project>
""", encoding="utf8")
def check_translated(generated, bin_dir, project):
    project.mkdir()
    write_project(project, bin_dir / "Scripting.Managed.dll")
    shutil.copyfile(generated, project / "Translated.g.cs")
    (project / "Program.cs").write_text("""using System;
using Checks;
ProbeData[] records = new ProbeData[2];
for (int i = 0; i < 2; ++i)
{
    records[i].Samples[2].Y = 4 + i;
    records[i].Axes[2] = 7 + i;
    records[i].Axes[3] = 10 + i;
    records[i].Pair.Weight = 13 + i;
}
foreach (int stride in new[] {160, 140})
{
    var bytes = new byte[stride * 2];
    if (stride == 160) ShaderWriters_LayoutProbe.Write0(records, bytes);
    else ShaderWriters_LayoutProbe.Write1(records, bytes);
    for (int i = 0; i < 2; ++i)
    {
        float Read(int offset) => BitConverter.ToSingle(bytes, i * stride + offset);
        if (Read(100) != 4+i || Read(stride == 160 ? 120 : 112) != 7+i ||
            Read(stride == 160 ? 128 : 116) != 10+i || Read(stride == 160 ? 152 : 136) != 13+i)
            throw new Exception($"LayoutProbe offset error {stride} {i}");
    }
}
Console.WriteLine("PASS LayoutProbe 160/140 two records");
""", encoding="utf8")
    command(["dotnet", "build", "Checks.csproj", "-c", "Release", "-p:Platform=AnyCPU", "--nologo", "-v:q"], project)
    result = command(["dotnet", project / "bin/Release/net8.0/Checks.dll"], project)
    check("PASS LayoutProbe 160/140 two records" in result, result)
    print(result.strip())


def check_managed(project, assembly):
    write_project(project, assembly)
    shutil.copyfile(FIXTURE, project / "Program.cs")
    # vcvars64 sets Platform=x64, which otherwise adds an extra directory to the output path.
    build = ["dotnet", "build", "Checks.csproj", "-c", "Release", "-p:Platform=AnyCPU", "--nologo", "-v:q"]
    command(build, project)
    result = command(["dotnet", project / "bin/Release/net8.0/Checks.dll"], project)
    check("PASS shader parameter storage" in result, result)
    print(result.strip())

    (project / "MissingResources.cs").write_text("""namespace Checks;
internal static class MissingResources
{
    internal static SceneColor.SceneParameters Scene() => new() { Camera = default };
    internal static Compatible.ProbeParameters Probe() => new() { Objects = default, Albedo = null! };
}
""", encoding="utf8")
    message = command(build + ["--no-restore"], project, success=False)
    check("CS9035" in message and "ObjectData" in message and "LinearSampler" in message,
          f"The compiler did not reject both omitted resource members.\n{message}")


def run(bin_dir):
    bin_dir = bin_dir.resolve()
    binary = bin_dir / "ShaderLibraryCompiler.exe"
    assembly = bin_dir / "Scripting.Managed.dll"
    check(binary.is_file() and assembly.is_file(), f"Build ShaderLibraryCompiler and Scripting.Managed before checking {bin_dir}")
    check(GENERATOR.is_file(), f"Shader parameter generator is missing: {GENERATOR}")
    with tempfile.TemporaryDirectory(prefix="shader parameters ") as work:
        base = Path(work)
        scene = reflect_pair(binary, SCENE, MODULE, base / "scene-layouts")
        compatible = reflect_pair(binary, PROBE, "Shaders/Compatible.slang", base / "compatible-layouts")
        drift = reflect_pair(binary, PROBE, "Shaders/LayoutProbe.slang", base / "drifting-layouts")
        project = base / "managed"
        project.mkdir()
        scene_cs = project / "SceneColor.g.cs"
        compatible_cs = project / "Compatible.g.cs"
        deterministic_source(scene, "SceneColor", scene_cs)
        deterministic_source(compatible, "Compatible", compatible_cs)
        generated = base / "LayoutProbe.g.cs"
        generate(drift, "LayoutProbe", generated)
        check_translated(generated, bin_dir, base / "translated")
        # A top-level ConstantBuffer has no parameter-v1 key, even when a
        # sibling ParameterBlock has distinct per-target record layouts.
        mixed = base / "mixed"
        (mixed / "Shaders").mkdir(parents=True)
        source = (PROBE / "Shaders/LayoutProbe.slang").read_text(encoding="utf8")
        source = source.replace("ParameterBlock<ProbeParameters> probe;",
            "ParameterBlock<ProbeParameters> probe;\nstruct Factor { float gain; }; ConstantBuffer<Factor> zFactor;")
        source = source.replace("return probe.albedo", "return zFactor.gain * probe.albedo")
        (mixed / "Shaders/LayoutProbe.slang").write_text(source, encoding="utf8")
        pair = reflect_pair(binary, mixed, "Shaders/LayoutProbe.slang", base / "mixed-layouts")
        for path in pair:
            blocks = fields(json.loads(path.read_bytes())["layout"]["parameters"])
            factor = blocks["zFactor"]["type"]
            check(factor["kind"] == "constantBuffer" and "layoutKey" not in factor and
                  blocks["probe"]["type"].get("layoutKey"), "missing mixed block fixture")
        generate(pair, "LayoutProbe", generated)
        check("class @ZFactor" in generated.read_text(encoding="utf8"), "omitted ConstantBuffer")
        check_translated(generated, bin_dir, base / "combined")
        print("PASS top-level ConstantBuffer with LayoutProbe")
        check_rejections(compatible, drift, compatible_cs, base / "rejections")
        check_managed(project, assembly)
        print("PASS dual-target compatibility, required resources, deterministic generation and preserved output")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo/bin")
    run(parser.parse_args().bin)
