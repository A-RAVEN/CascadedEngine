#!/usr/bin/env python3
"""Unit & adversarial regression tests for PKG-03 (managed split, assembly pruning & 3-channel verifier).

Covers:
1. Real engine binaries (Scripting.Managed.dll, Scripting.Editor.dll, GameScripts.dll, *.deps.json)
   ECMA-335 + deps.json isolation verification.
2. Export-time excludeAssemblies ('*.DebugTools') pruning an unreferenced assembly + report-json.
3. Fail-closed ECMA-335 AssemblyRef violation when GameScripts statically references an excluded assembly.
4. Fail-closed ECMA-335 ModuleRef violation when GameScripts P/Invokes an excluded native DLL.
5. Fail-closed deps.json forbidden dependency (Microsoft.Web.WebView2) and corrupted CLR metadata.
6. Fail-closed forbidden editor module inclusion, protected core exclusion, include/exclude conflict,
   release diagnostic-module rejection, missing optional module rejection, and positive development
   optional-module inclusion.

Zero bare `assert` statements; safe under `python -O -B`.
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True

REPO_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = REPO_ROOT / "Tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import export_standalone as exp  # noqa: E402


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(f"FAIL: {msg}")


def run_cmd(cmd: list[str], cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}
    return subprocess.run(cmd, cwd=cwd or REPO_ROOT, env=env, capture_output=True, text=True)


def run_export(extra_args: list[str]) -> subprocess.CompletedProcess[str]:
    cmd = [sys.executable, "-O", "-B", str(TOOLS_DIR / "export_standalone.py"), *extra_args]
    return run_cmd(cmd, cwd=REPO_ROOT)


def write_utf8(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def create_minimal_project(root: Path, name: str) -> Path:
    proj = root / name
    write_utf8(
        proj / "EditorProject.json",
        json.dumps(
            {
                "schemaVersion": 2,
                "name": name,
                "defaultScene": "Scenes/Main.scene",
            },
            indent=2,
        )
        + "\n",
    )
    write_utf8(
        proj / "CAAssets" / "Scenes" / "Main.scene",
        json.dumps({"formatVersion": 4, "scene": {"entities": []}}, indent=2) + "\n",
    )
    return proj


def build_dotnet_project(csproj: Path, out_dir: Path) -> None:
    dotnet = shutil.which("dotnet")
    require(dotnet is not None, "dotnet SDK is required to compile synthetic test assemblies")
    res = run_cmd(
        [
            dotnet,
            "build",
            str(csproj),
            "-c",
            "Release",
            "--nologo",
            "-v:q",
            "--disable-build-servers",
            "-p:NuGetAudit=false",
            "-o",
            str(out_dir),
        ],
        cwd=csproj.parent,
    )
    require(res.returncode == 0, f"dotnet build failed for {csproj}:\n{res.stdout}\n{res.stderr}")


def test_real_engine_binaries(bin_dir: Path) -> None:
    managed_dll = bin_dir / "Scripting.Managed.dll"
    editor_dll = bin_dir / "Scripting.Editor.dll"
    game_dll = bin_dir / "GameScripts.dll"
    require(managed_dll.is_file(), f"Missing {managed_dll}")
    require(editor_dll.is_file(), f"Missing {editor_dll}")
    require(game_dll.is_file(), f"Missing {game_dll}")

    m_meta = exp.read_clr_metadata_refs(managed_dll)
    require(m_meta["is_managed"] is True, "Scripting.Managed.dll must be parsed as managed")
    require(m_meta["assembly"] == "Scripting.Managed", f"Unexpected assembly name: {m_meta['assembly']}")
    m_refs_low = {r.lower() for r in m_meta["assembly_refs"]}
    require("scripting.editor" not in m_refs_low, f"Scripting.Managed.dll references Scripting.Editor: {m_meta['assembly_refs']}")
    require(
        not any("webview2" in r for r in m_refs_low),
        f"Scripting.Managed.dll references WebView2: {m_meta['assembly_refs']}",
    )
    m_mods_low = {r.lower() for r in m_meta["module_refs"]}
    require(
        not any(bad in r for r in m_mods_low for bad in ("webview2", "cefwebview", "imgui")),
        f"Scripting.Managed.dll P/Invokes forbidden editor native DLL: {m_meta['module_refs']}",
    )

    e_meta = exp.read_clr_metadata_refs(editor_dll)
    require(e_meta["is_managed"] is True, "Scripting.Editor.dll must be parsed as managed")
    require(e_meta["assembly"] == "Scripting.Editor", f"Unexpected editor assembly name: {e_meta['assembly']}")
    e_refs_low = {r.lower() for r in e_meta["assembly_refs"]}
    require("scripting.managed" in e_refs_low, f"Scripting.Editor.dll must reference Scripting.Managed: {e_meta['assembly_refs']}")
    require(
        any("webview2" in r for r in e_refs_low),
        f"Scripting.Editor.dll expected to hold WebView2 reference (non-vacuous check): {e_meta['assembly_refs']}",
    )

    g_meta = exp.read_clr_metadata_refs(game_dll)
    require(g_meta["is_managed"] is True, "GameScripts.dll must be parsed as managed")
    g_refs_low = {r.lower() for r in g_meta["assembly_refs"]}
    require("scripting.editor" not in g_refs_low, f"GameScripts.dll references Scripting.Editor: {g_meta['assembly_refs']}")
    require(
        not any("webview2" in r for r in g_refs_low),
        f"GameScripts.dll references WebView2: {g_meta['assembly_refs']}",
    )

    for deps_name in ("Scripting.Managed.deps.json", "GameScripts.deps.json"):
        deps_path = bin_dir / deps_name
        require(deps_path.is_file(), f"Missing {deps_path}")
        refs = exp._collect_deps_json_references(deps_path)
        for ref in refs:
            low = ref.lower()
            require("scripting.editor" not in low, f"{deps_name} contains Scripting.Editor: {ref}")
            require("webview2" not in low, f"{deps_name} contains WebView2: {ref}")

    print("[PASS] 1. Real engine binaries ECMA-335 + deps.json isolation verified")


def test_pruning_and_3channel_verifier(build_dir: Path, scratch: Path) -> None:
    bin_dir = build_dir / "bin"
    host_dll = bin_dir / "Scripting.Managed.dll"

    # Compile Helper.Debug.dll (standalone class library)
    helper_dir = scratch / "src_helper"
    write_utf8(
        helper_dir / "Helper.Debug.csproj",
        """<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net8.0</TargetFramework>
    <AssemblyName>Helper.Debug</AssemblyName>
  </PropertyGroup>
</Project>
""",
    )
    write_utf8(
        helper_dir / "DebugHelper.cs",
        """namespace Helper.Debug;
public static class DebugHelper
{
    public static int Value() => 42;
}
""",
    )
    helper_out = scratch / "out_helper"
    build_dotnet_project(helper_dir / "Helper.Debug.csproj", helper_out)

    # Compile MyGame.DebugTools.dll (unreferenced standalone debug assembly)
    dbg_dir = scratch / "src_dbgtools"
    write_utf8(
        dbg_dir / "MyGame.DebugTools.csproj",
        """<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net8.0</TargetFramework>
    <AssemblyName>MyGame.DebugTools</AssemblyName>
  </PropertyGroup>
</Project>
""",
    )
    write_utf8(
        dbg_dir / "CheatOverlay.cs",
        """namespace MyGame.DebugTools;
public static class CheatOverlay { public static string Tag() => "cheat"; }
""",
    )
    dbg_out = scratch / "out_dbgtools"
    build_dotnet_project(dbg_dir / "MyGame.DebugTools.csproj", dbg_out)

    # Case 2: Clean GameScripts.dll + unreferenced MyGame.DebugTools.dll -> pruned cleanly
    clean_dir = scratch / "src_clean_game"
    write_utf8(
        clean_dir / "GameScripts.csproj",
        f"""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net8.0</TargetFramework>
    <AssemblyName>GameScripts</AssemblyName>
  </PropertyGroup>
  <ItemGroup>
    <Reference Include="Scripting.Managed"><HintPath>{host_dll}</HintPath><Private>false</Private></Reference>
  </ItemGroup>
</Project>
""",
    )
    write_utf8(
        clean_dir / "Game.cs",
        """using Scripting.Managed;
public sealed class CleanGame : IGameScript
{
    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext u) { }
}
""",
    )
    clean_out = scratch / "out_clean_game"
    build_dotnet_project(clean_dir / "GameScripts.csproj", clean_out)
    shutil.copy2(dbg_out / "MyGame.DebugTools.dll", clean_out / "MyGame.DebugTools.dll")

    proj_clean = create_minimal_project(scratch, "CleanPruneProj")
    export_clean = scratch / "export_clean"
    report_clean = scratch / "report_clean.json"
    res = run_export(
        [
            "--project", str(proj_clean),
            "--output", str(export_clean),
            "--build-dir", str(build_dir),
            "--backend", "vulkan",
            "--assembly", str(clean_out / "GameScripts.dll"),
            "--profile", "release",
            "--exclude-assembly", "*.DebugTools",
            "--report-json", str(report_clean),
        ]
    )
    require(res.returncode == 0, f"Case 2 clean prune export failed:\n{res.stdout}\n{res.stderr}")
    require(not (export_clean / "Game" / "MyGame.DebugTools.dll").exists(), "MyGame.DebugTools.dll must be pruned")
    require((export_clean / "Game" / "GameScripts.dll").is_file(), "GameScripts.dll must be retained")
    rep = json.loads(report_clean.read_text(encoding="utf-8"))
    require(rep["profile"] == "release", f"Expected release profile, got {rep.get('profile')}")
    require("MyGame.DebugTools.dll" in rep["prunedAssemblies"], f"prunedAssemblies missing DebugTools: {rep}")
    require("Game/GameScripts.dll" in rep["retainedAssemblies"], f"retainedAssemblies missing GameScripts: {rep}")
    require(rep["dependencyAudit"]["status"] == "ok", f"dependencyAudit not ok: {rep}")
    require(rep["dependencyAudit"]["clrChecked"] >= 2, f"Expected >=2 CLR assemblies audited: {rep}")
    print("[PASS] 2. excludeAssemblies='*.DebugTools' pruned cleanly with report-json")

    # Case 3a: Static AssemblyRef violation -> fail-closed & cleanup
    ref_dir = scratch / "src_ref_game"
    write_utf8(
        ref_dir / "GameScripts.csproj",
        f"""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net8.0</TargetFramework>
    <AssemblyName>GameScripts</AssemblyName>
  </PropertyGroup>
  <ItemGroup>
    <Reference Include="Scripting.Managed"><HintPath>{host_dll}</HintPath><Private>false</Private></Reference>
    <Reference Include="Helper.Debug"><HintPath>{helper_out / 'Helper.Debug.dll'}</HintPath></Reference>
  </ItemGroup>
</Project>
""",
    )
    write_utf8(
        ref_dir / "Game.cs",
        """using Scripting.Managed;
public sealed class RefGame : IGameScript
{
    public int Last;
    public void OnEngineReady() { Last = Helper.Debug.DebugHelper.Value(); }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext u) { }
}
""",
    )
    ref_out = scratch / "out_ref_game"
    build_dotnet_project(ref_dir / "GameScripts.csproj", ref_out)
    require((ref_out / "Helper.Debug.dll").is_file(), "Helper.Debug.dll should be copied beside ref GameScripts.dll")

    export_ref = scratch / "export_ref_fail"
    res = run_export(
        [
            "--project", str(proj_clean),
            "--output", str(export_ref),
            "--build-dir", str(build_dir),
            "--backend", "vulkan",
            "--assembly", str(ref_out / "GameScripts.dll"),
            "--exclude-assembly", "Helper.Debug",
        ]
    )
    combined = res.stdout + "\n" + res.stderr
    require(res.returncode != 0, "Case 3a must fail-closed when GameScripts statically references excluded Helper.Debug")
    require("E_EXPORT_DEP_VIOLATION" in combined and "ECMA-335-AssemblyRef" in combined and "Helper.Debug" in combined,
            f"Case 3a diagnostic missing expected markers:\n{combined}")
    require(not export_ref.exists(), "Case 3a failed export must not leave half-baked export_dir behind")
    print("[PASS] 3a. ECMA-335 AssemblyRef violation blocked fail-closed & cleaned up")

    # Case 3b: P/Invoke ModuleRef violation -> fail-closed & cleanup
    pinv_dir = scratch / "src_pinv_game"
    write_utf8(
        pinv_dir / "GameScripts.csproj",
        f"""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net8.0</TargetFramework>
    <AssemblyName>GameScripts</AssemblyName>
  </PropertyGroup>
  <ItemGroup>
    <Reference Include="Scripting.Managed"><HintPath>{host_dll}</HintPath><Private>false</Private></Reference>
  </ItemGroup>
</Project>
""",
    )
    write_utf8(
        pinv_dir / "Game.cs",
        """using System.Runtime.InteropServices;
using Scripting.Managed;
public sealed class PInvokeGame : IGameScript
{
    [DllImport("ExcludedNative.dll")]
    private static extern int NativePing();
    public int Last;
    public void OnEngineReady() { if (Last == -999) Last = NativePing(); }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext u) { }
}
""",
    )
    pinv_out = scratch / "out_pinv_game"
    build_dotnet_project(pinv_dir / "GameScripts.csproj", pinv_out)
    # Place a real native DLL renamed to ExcludedNative.dll alongside GameScripts.dll
    shutil.copy2(bin_dir / "ThreadManager.dll", pinv_out / "ExcludedNative.dll")

    export_pinv = scratch / "export_pinv_fail"
    res = run_export(
        [
            "--project", str(proj_clean),
            "--output", str(export_pinv),
            "--build-dir", str(build_dir),
            "--backend", "vulkan",
            "--assembly", str(pinv_out / "GameScripts.dll"),
            "--exclude-module", "ExcludedNative",
        ]
    )
    combined = res.stdout + "\n" + res.stderr
    require(res.returncode != 0, "Case 3b must fail-closed when GameScripts P/Invokes excluded native DLL")
    require("E_EXPORT_DEP_VIOLATION" in combined and "ECMA-335-ModuleRef" in combined and "ExcludedNative" in combined,
            f"Case 3b diagnostic missing expected markers:\n{combined}")
    require(not export_pinv.exists(), "Case 3b failed export must not leave half-baked export_dir behind")
    print("[PASS] 3b. ECMA-335 ModuleRef P/Invoke violation blocked fail-closed & cleaned up")

    # Case 4a: Poisoned .deps.json declaring Microsoft.Web.WebView2 -> fail-closed
    poison_out = scratch / "out_poison_deps"
    shutil.copytree(clean_out, poison_out)
    (poison_out / "MyGame.DebugTools.dll").unlink(missing_ok=True)
    write_utf8(
        poison_out / "GameScripts.deps.json",
        json.dumps(
            {
                "runtimeTarget": {"name": ".NETCoreApp,Version=v8.0"},
                "targets": {
                    ".NETCoreApp,Version=v8.0": {
                        "GameScripts/1.0.0": {
                            "dependencies": {"Microsoft.Web.WebView2": "1.0.4370.26"},
                            "runtime": {"GameScripts.dll": {}},
                        }
                    }
                },
                "libraries": {"Microsoft.Web.WebView2/1.0.4370.26": {"type": "package"}},
            },
            indent=2,
        ),
    )
    export_poison = scratch / "export_poison_deps"
    res = run_export(
        [
            "--project", str(proj_clean),
            "--output", str(export_poison),
            "--build-dir", str(build_dir),
            "--backend", "vulkan",
            "--assembly", str(poison_out / "GameScripts.dll"),
        ]
    )
    combined = res.stdout + "\n" + res.stderr
    require(res.returncode != 0, "Case 4a must fail-closed on .deps.json containing WebView2")
    require("E_EXPORT_DEP_VIOLATION" in combined and "deps.json" in combined and "WebView2" in combined,
            f"Case 4a diagnostic missing expected markers:\n{combined}")
    require(not export_poison.exists(), "Case 4a failed export must not leave half-baked export_dir behind")
    print("[PASS] 4a. Forbidden .deps.json entry blocked fail-closed")

    # Case 4b: Corrupted/truncated CLR metadata (BSJB overwritten) -> fail-closed
    corrupt_out = scratch / "out_corrupt_clr"
    shutil.copytree(clean_out, corrupt_out)
    (corrupt_out / "MyGame.DebugTools.dll").unlink(missing_ok=True)
    corrupt_dll = corrupt_out / "CorruptHelper.dll"
    raw_bytes = bytearray((helper_out / "Helper.Debug.dll").read_bytes())
    bsjb_pos = raw_bytes.find(b"BSJB")
    require(bsjb_pos > 0, "Expected BSJB signature in Helper.Debug.dll")
    raw_bytes[bsjb_pos : bsjb_pos + 4] = b"XXXX"
    corrupt_dll.write_bytes(bytes(raw_bytes))

    threw_clr = False
    try:
        exp.read_clr_metadata_refs(corrupt_dll)
    except exp.ClrMetadataError:
        threw_clr = True
    require(threw_clr, "read_clr_metadata_refs must raise ClrMetadataError on corrupted BSJB signature")

    export_corrupt = scratch / "export_corrupt_clr"
    res = run_export(
        [
            "--project", str(proj_clean),
            "--output", str(export_corrupt),
            "--build-dir", str(build_dir),
            "--backend", "vulkan",
            "--assembly", str(corrupt_out / "GameScripts.dll"),
        ]
    )
    combined = res.stdout + "\n" + res.stderr
    require(res.returncode != 0, "Case 4b must fail-closed on corrupted CLR metadata")
    require("E_EXPORT_BAD_CLR_METADATA" in combined, f"Case 4b missing E_EXPORT_BAD_CLR_METADATA:\n{combined}")
    require(not export_corrupt.exists(), "Case 4b failed export must not leave half-baked export_dir behind")
    print("[PASS] 4b. Corrupted CLR metadata blocked fail-closed")

    # Case 5: Rule validation & development profile optional module inclusion
    base_args = [
        "--project", str(proj_clean),
        "--build-dir", str(build_dir),
        "--backend", "vulkan",
        "--assembly", str(clean_out / "GameScripts.dll"),
    ]
    for label, extra, marker in (
        ("forbidden editor module in release", ["--output", str(scratch / "e_forb1"), "--profile", "release", "--include-module", "Scripting.Editor"], "E_PUBLISH_FORBIDDEN_MODULE"),
        ("forbidden editor module in development", ["--output", str(scratch / "e_forb2"), "--profile", "development", "--include-module", "CefWebView"], "E_PUBLISH_FORBIDDEN_MODULE"),
        ("exclude core Scripting.Managed", ["--output", str(scratch / "e_core1"), "--exclude-assembly", "Scripting.Managed"], "E_PUBLISH_PROTECTED_ASSEMBLY"),
        ("exclude main GameScripts", ["--output", str(scratch / "e_core2"), "--exclude-assembly", "GameScripts"], "E_PUBLISH_PROTECTED_ASSEMBLY"),
        ("include/exclude module conflict", ["--output", str(scratch / "e_conf"), "--profile", "development", "--include-module", "DiagMod", "--exclude-module", "DiagMod"], "E_PUBLISH_MODULE_CONFLICT"),
        ("diagnostic module in release", ["--output", str(scratch / "e_diag_rel"), "--profile", "release", "--include-module", "Profiler_Builtin"], "E_PUBLISH_MODULE_PROFILE"),
        ("missing requested module in development", ["--output", str(scratch / "e_miss"), "--profile", "development", "--include-module", "NonExistentDiagModule"], "E_EXPORT_MISSING_MODULE"),
        ("bracket glob class [!gs]* rejected", ["--output", str(scratch / "e_glob1"), "--exclude-assembly", "[!gs]*"], "E_PUBLISH_RULE"),
        ("bracket glob class [g]amescripts rejected", ["--output", str(scratch / "e_glob2"), "--exclude-assembly", "[g]amescripts"], "E_PUBLISH_RULE"),
    ):
        r = run_export(base_args + extra)
        out = r.stdout + "\n" + r.stderr
        require(r.returncode != 0, f"Case 5 ({label}) expected non-zero exit")
        require(marker in out, f"Case 5 ({label}) missing '{marker}':\n{out}")

    # Positive development profile with a real optional native DLL present in a temporary build-dir overlay
    dev_build = scratch / "dev_build_overlay"
    dev_bin = dev_build / "bin"
    shutil.copytree(bin_dir / "PresentationShaders", dev_bin / "PresentationShaders")
    if (bin_dir / "PresentationShaders.shader-manifests").is_dir():
        shutil.copytree(bin_dir / "PresentationShaders.shader-manifests", dev_bin / "PresentationShaders.shader-manifests")
    for f in bin_dir.iterdir():
        if f.is_file() and f.suffix.lower() in (".exe", ".dll", ".json"):
            shutil.copy2(f, dev_bin / f.name)
    # Use a real clean native DLL copied under an optional diagnostic module name
    shutil.copy2(bin_dir / "ThreadManager.dll", dev_bin / "OptionalDiagStub.dll")

    export_dev = scratch / "export_dev_ok"
    report_dev = scratch / "report_dev.json"
    r_dev = run_export(
        [
            "--project", str(proj_clean),
            "--output", str(export_dev),
            "--build-dir", str(dev_build),
            "--backend", "vulkan",
            "--assembly", str(clean_out / "GameScripts.dll"),
            "--profile", "development",
            "--exclude-assembly", "*.DebugTools",
            "--include-module", "OptionalDiagStub",
            "--report-json", str(report_dev),
        ]
    )
    require(r_dev.returncode == 0, f"Case 5 positive development export failed:\n{r_dev.stdout}\n{r_dev.stderr}")
    require((export_dev / "OptionalDiagStub.dll").is_file(), "OptionalDiagStub.dll must be present in development export")
    rep_dev = json.loads(report_dev.read_text(encoding="utf-8"))
    require(rep_dev["profile"] == "development", f"Expected development profile: {rep_dev}")
    require("OptionalDiagStub.dll" in rep_dev["retainedModules"], f"retainedModules missing OptionalDiagStub: {rep_dev}")
    require("MyGame.DebugTools.dll" in rep_dev["prunedAssemblies"], f"prunedAssemblies missing DebugTools: {rep_dev}")

    # Verify Channel 3 (.deps.json) also inspects 'resources' (satellite assemblies) and 'compile' sections
    for bad_sec, bad_path in (
        ("resources", "zh-Hans/Scripting.Editor.resources.dll"),
        ("compile", "lib/net8.0/Microsoft.Web.WebView2.Core.dll"),
    ):
        deps_dir = scratch / f"deps_sec_{bad_sec}"
        deps_dir.mkdir(parents=True, exist_ok=True)
        (deps_dir / "Sample.deps.json").write_text(
            json.dumps({
                "targets": {
                    ".NETCoreApp,Version=v8.0": {
                        "Sample/1.0.0": {
                            bad_sec: {bad_path: {}}
                        }
                    }
                },
                "libraries": {"Sample/1.0.0": {"type": "project"}},
            }),
            encoding="utf-8",
        )
        v_sec, _st = exp.audit_export_dependencies(deps_dir)
        require(len(v_sec) > 0, f"Channel 3 .deps.json must detect forbidden entry in '{bad_sec}': {bad_path}")

    print("[PASS] 5. Profile, glob-class, .deps.json resources/compile & module boundary rules + positive development export verified")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Verify PKG-03 managed split & assembly pruning.")
    parser.add_argument(
        "--build-dir",
        default=str(REPO_ROOT / "out" / "build" / "x64-relWithDebugInfo"),
        help="Engine build directory containing bin/",
    )
    args = parser.parse_args(argv)
    build_dir = Path(args.build_dir).resolve()
    bin_dir = build_dir / "bin"
    require(bin_dir.is_dir(), f"Build bin directory not found: {bin_dir}")

    test_real_engine_binaries(bin_dir)
    with tempfile.TemporaryDirectory(prefix="cascaded-pkg03-test-") as tmp:
        test_pruning_and_3channel_verifier(build_dir, Path(tmp))

    print("ALL PKG-03 ASSEMBLY PRUNING & 3-CHANNEL VERIFIER TESTS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
