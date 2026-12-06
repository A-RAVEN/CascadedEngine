"""Compile negative generator fixtures and round-trip a renamed CLR type without JSON reflection."""
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import re
import subprocess
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parents[1]
GAME = ROOT / "Scripting/Game/Cascaded.Game.csproj"
ENGINE = ROOT / "Scripting/Managed/bin/Debug/net8.0/Scripting.Managed.dll"
ANALYZER = ROOT / "Scripting/AssetGenerator/bin/Debug/netstandard2.0/Cascaded.AssetGenerator.dll"

MODEL = """using Scripting.Managed.Assets;
using System.Collections.Generic;
[AssetType("fixture.value", Version = 1)]
public sealed partial class Sample
{
    public Payload Data;
    public List<Payload[]> Rows { get; set; }
}
public struct Payload
{
    public ulong Count;
    public double Weight;
    public string Name;
}
"""
PROGRAM = '''using System;
using System.IO;
using System.Text.Json;
using Scripting.Managed.Assets;
if (JsonSerializer.IsReflectionEnabledByDefault) throw new Exception("reflection enabled");
const string file = "previous.asset";
if (args[0] == "write")
{
    var independent = (Sample)GeneratedAssetCodec.Decode(
        """{"data":{"Rows":[],"Data":{"Count":7,"Weight":0.5,"Name":"tree"}},"version":1,"type":"fixture.value"}"""u8, file);
    if (independent.Rows.Count != 0 || independent.Data.Count != 7 || independent.Data.Weight != 0.5 ||
        independent.Data.Name != "tree") throw new Exception("hand-authored JSON");
    File.WriteAllBytes(file, new Sample { Data = new Payload { Count = ulong.MaxValue, Weight = 1.25, Name = null },
        Rows = new() { Array.Empty<Payload>(), null } }.Serialize());
    using var json = JsonDocument.Parse(File.ReadAllBytes(file));
    var data = json.RootElement.GetProperty("data");
    if (json.RootElement.GetProperty("type").GetString() != "fixture.value" ||
        data.GetProperty("Data").GetProperty("Count").GetUInt64() != ulong.MaxValue ||
        data.GetProperty("Rows")[1].ValueKind != JsonValueKind.Null) throw new Exception("encoded JSON");
}
else
{
    var model = (Sample)GeneratedAssetCodec.Decode(File.ReadAllBytes(file), file);
    if (model.Data.Count != ulong.MaxValue || model.Data.Weight != 1.25 || model.Data.Name != null ||
        model.Rows.Count != 2 || model.Rows[0].Length != 0 || model.Rows[1] != null) throw new Exception("fields");
}
'''
CASES = {
    "duplicate": (MODEL + '[AssetType("fixture.value")] public sealed partial class Other {}', "Duplicate", "Other"),
    "version": (MODEL.replace("Version = 1", "Version = 0"), "Version", "Sample"),
    "constructor": (MODEL.replace("public Payload Data;", "private Sample() {} public Payload Data;"),
                    "constructor", "Sample"),
    "delegate": (MODEL.replace("public ulong Count;", "public System.Action Callback;"),
                 "Callback", "Payload.Callback"),
    "cycle": (MODEL.replace("public ulong Count;", "public Sample Back;"), "recursive", "Payload.Back"),
    "empty-id": (MODEL.replace("fixture.value", " "), "stable ID", "Sample"),
}


def command(args, folder, success=True):
    result = subprocess.run(args, cwd=folder, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            encoding="utf-8", errors="replace", timeout=180,
                            env={**os.environ, "DOTNET_CLI_UI_LANGUAGE": "en-US"})
    if (result.returncode == 0) != success:
        raise RuntimeError(result.stdout)
    return result.stdout


def run():
    command(["dotnet", "build", str(GAME), "-v:q"], ROOT)
    project = f"""<Project Sdk="Microsoft.NET.Sdk">
      <PropertyGroup><TargetFramework>net8.0</TargetFramework><OutputType>Exe</OutputType>
        <EmitCompilerGeneratedFiles>true</EmitCompilerGeneratedFiles>
        <JsonSerializerIsReflectionEnabledByDefault>false</JsonSerializerIsReflectionEnabledByDefault>
      </PropertyGroup><ItemGroup>
        <Reference Include="Scripting.Managed"><HintPath>{escape(str(ENGINE))}</HintPath></Reference>
        <Analyzer Include="{escape(str(ANALYZER))}" />
      </ItemGroup></Project>"""
    tmp = ROOT / "tmp"
    tmp.mkdir(exist_ok=True)
    with TemporaryDirectory(prefix="asset-codecs-", dir=tmp) as folder:
        folder = Path(folder)
        (folder / "Fixture.csproj").write_text(project, encoding="utf-8")
        model = folder / "Data.cs"
        program = folder / "Program.cs"
        program.write_text(PROGRAM, encoding="utf-8")
        for label, (bad, message, member) in CASES.items():
            model.write_text(bad, encoding="utf-8")
            output = command(["dotnet", "build", "-v:q"], folder, success=False)
            lines = [s for s in output.splitlines() if re.search(r"Data\.cs\(\d+,\d+\).*error CAAS001", s)]
            if not any(message in s and member in s for s in lines):
                raise RuntimeError(output)
            print(label + ": " + lines[0], flush=True)
        for name, mode in [("Sample", "write"), ("Renamed", "read")]:
            model.write_text(MODEL.replace("Sample", name), encoding="utf-8")
            program.write_text(PROGRAM.replace("Sample", name), encoding="utf-8")
            command(["dotnet", "build", "-v:q"], folder)
            command(["dotnet", "bin/Debug/net8.0/Fixture.dll", mode], folder)
        # Compile a nested resource declaration as well as a nested payload.
        nested = MODEL.replace('[AssetType(', 'public partial class Content {\n[AssetType(', 1)
        nested = nested.replace('public struct Payload', '}\npublic struct Payload')
        model.write_text(nested, encoding="utf-8")
        program.write_text(PROGRAM.replace("Sample", "Content.Sample"), encoding="utf-8")
        command(["dotnet", "build", "-v:q"], folder)
        command(["dotnet", "bin/Debug/net8.0/Fixture.dll", "read"], folder)
        emitted = "\n".join(p.read_text(encoding="utf-8-sig") for p in (folder / "obj").rglob("*.g.cs"))
        for required in ["Utf8JsonReader", "Utf8JsonWriter", "value.@Weight", "GeneratedAssetCodec.Register("]:
            assert required in emitted, required
        for forbidden in ["GetTypes(", "GetFields(", "GetProperties(", "Activator.", "JsonSerializer.", "System.Reflection."]:
            assert forbidden not in emitted, forbidden
        for manifest in [folder / "bin/Debug/net8.0/Fixture.deps.json",
                         GAME.parent / "bin/Debug/net8.0/GameScripts.deps.json"]:
            deps = manifest.read_text(encoding="utf-8")
            assert "CodeAnalysis" not in deps and "AssetGenerator" not in deps, manifest
        print("CLR rename, generated source inspection and reflection-disabled roundtrip passed.")


if __name__ == "__main__":
    run()
