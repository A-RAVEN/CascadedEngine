"""Compile two actual packages and a game with reflection-disabled scene value codecs."""
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "Test/Fixtures/SceneComponents"
GENERATOR = ROOT / "Scripting/AssetGenerator/Cascaded.AssetGenerator.csproj"
ENGINE = ROOT / "Scripting/Managed/Scripting.Managed.csproj"


def add_generator(group):
    ET.SubElement(group, "ProjectReference", Include=str(GENERATOR),
                  OutputItemType="Analyzer", ReferenceOutputAssembly="false")


def add_editor_fixtures(project):
    for name in ["Counter", "Sampler", "Game"]:
        path = (project / f"Packages/{name}/Fixture.{name}.csproj" if name != "Game"
                else project / "Scripting/Game/Cascaded.Game.csproj")
        tree = ET.parse(path)
        add_generator(ET.SubElement(tree.getroot(), "ItemGroup"))
        tree.write(path, encoding="utf-8")
        if name == "Game":
            for file in ("Rigid.cs", "Probe.cs"):
                shutil.copyfile(FIXTURE / file, project / "CAResources" / file)
        else:
            shutil.copyfile(FIXTURE / (name + ".cs"), path.parent / "Box.cs")


def project_file(folder, name, references=()):
    folder.mkdir()
    project = ET.Element("Project", Sdk="Microsoft.NET.Sdk")
    properties = ET.SubElement(project, "PropertyGroup")
    for key, value in dict(TargetFramework="net8.0", EmitCompilerGeneratedFiles="true",
                           JsonSerializerIsReflectionEnabledByDefault="false",
                           OutputType="Exe" if references else "Library").items():
        ET.SubElement(properties, key).text = value
    items = ET.SubElement(project, "ItemGroup")
    add_generator(items)
    for dependency in [ENGINE, *references]:
        ET.SubElement(items, "ProjectReference", Include=str(dependency))
    path = folder / (name + ".csproj")
    ET.ElementTree(project).write(path)
    return path


def run():
    (ROOT / "tmp").mkdir(exist_ok=True)
    folder = Path(tempfile.mkdtemp(dir=ROOT / "tmp", prefix="scene-codecs-"))
    print(folder, flush=True)
    refs = []
    for package in ("Counter", "Sampler"):
        ref = project_file(folder / package, "Fixture." + package)
        refs.append(ref)
        shutil.copyfile(FIXTURE / f"{package}.cs", ref.parent / "Box.cs")
    game = project_file(folder / "Game", "GameScripts", refs)
    for file in ("Rigid.cs", "Verify.cs"):
        shutil.copyfile(FIXTURE / file, game.parent / file)
    bad = game.parent / "Bad.cs"
    build = ["dotnet", "build", str(game), "-p:NuGetAudit=false", "-v:q"]
    cases = [
        ('[SceneComponent(" ")] public struct Bad {}', "stable ID"),
        ('[SceneComponent("bad", Version=0)] public struct Bad {}', "positive Version"),
        ('[SceneComponent("bad")] public struct A1 {} [SceneComponent("bad")] public struct Bad {}', "Duplicate ID"),
        ('[SceneComponent("bad"), System.Runtime.CompilerServices.InlineArray(3)] '
         'public struct Bad { public int X; }', "Inline arrays"),
        ('[SceneComponent("bad"), System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Explicit)] '
         'public struct Bad { [System.Runtime.InteropServices.FieldOffset(0)] public int X; '
         '[System.Runtime.InteropServices.FieldOffset(0)] public int Y; }', "Explicit layout on 'X'"),
    ]
    for declaration in ["public readonly int X;", "public string X;", "private int X;", "public int X {get;set;}",
                        "public E X; } [System.Flags] public enum E { A", "public E X; } public enum E : byte { A",
                        "public E X; } public enum E { A=1,B=1"]:
        cases.append(('[SceneComponent("bad")] public struct Bad { ' + declaration + ' }', "X"))
    for source, expected in cases:
        bad.write_text("using Scripting.Managed.Scene;\n" + source, encoding="utf-8")
        result = subprocess.run(build, capture_output=True, text=True, encoding="utf-8", errors="replace",
                                env=dict(os.environ, DOTNET_CLI_UI_LANGUAGE="en-US"), timeout=120)
        matches = [line for line in result.stdout.splitlines() if re.search(r"Bad.cs\(2,\d+\).*error CASC001", line)
                   and "Bad:" in line and expected in line]
        if not result.returncode or not matches:
            raise AssertionError(result.stdout[-3500:] + result.stderr)
        print(matches[0], flush=True)
    bad.write_text("", encoding="utf-8")
    subprocess.run(build, check=True, timeout=120)
    check_generated(folder)
    subprocess.run(["dotnet", game.parent / "bin/Debug/net8.0/GameScripts.dll"], check=True, timeout=30)


def check_generated(folder):
    emitted = list(folder.rglob("Cascaded.SceneComponents.g.cs"))
    if len(emitted) != 3:
        raise AssertionError(emitted)
    for path in emitted:
        text = path.read_text(encoding="utf-8-sig")
        if not ("static c => c.@" in text and "static (c, v)" in text):
            raise AssertionError('missing generated component accessors')
        for forbidden in ("Reflection", "Activator", "GetField", "GetProperty", "JsonSerializer", "Asset", "Resource"):
            if forbidden in text:
                raise AssertionError(path)


if __name__ == "__main__":
    run()
