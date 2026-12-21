#!/usr/bin/env python3
"""运行 C++ 图录制基准，默认也检查独立 C# 工程的结构与逐字节读回。"""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import shutil
import tempfile
from xml.sax.saxutils import escape


ROOT = Path(__file__).resolve().parents[1]
TEST = "TestGeneratedGraph"
BACKENDS = ("vulkan", "d3d12")


def check_handle_names(text, *, bounded=True):
    if "[graph-name] verified external owners and UTF-8 bytes after GC" not in text:
        raise RuntimeError("缺少原生句柄类型与 UTF-8 名称回读")
    lengths = {"external": 0, "ascii": 6, "unicode": 10, "zero": 3, "surrogate": 3,
               "n255": 255, "n256": 256, "n257": 257, "long": 4096}
    pending = {(kind, case, i) for kind in ("image", "buffer") for case in lengths for i in range(5)}
    for row in re.finditer(r"\[graph-name\] kind=(\w+) case=(\w+) bytes=(\d+) round=(\d+) "
                           r"count=(\d+) create=(\d+) encode=(\d+) record=(\d+)", text):
        kind, case = row[1], row[2]
        size, index, count, create, encode, record = map(int, row.groups()[2:])
        key = kind, case, index
        if (key not in pending or size != lengths[case] or count != 64 or create <= 0 or
                encode < size * count or record > encode):
            raise RuntimeError(f"句柄分配样本异常 {row[0]}")
        if bounded and size <= 256 and case != "surrogate" and record:
            raise RuntimeError(f"短名称仍有临时分配 {row[0]}")
        if not bounded and record != encode:
            raise RuntimeError(f"旧版分配对照不匹配 {row[0]}")
        pending.remove(key)
    if pending:
        raise RuntimeError(f"缺少句柄分配样本 {sorted(pending)}")


def check_parameters(text):
    if text.count("[snapshot] parents=2 finalizer=0 drain=1 close=0") != 1:
        raise RuntimeError("missing unique last-parent return")
    for op in ("capture", "replay", "return"):
        if f"[snapshot] {op} admitted, closing, drained=1,2, late=0" not in text:
            raise RuntimeError(f"missing snapshot barrier {op}")
    if not re.search(r"\[snapshot\] native=\d+,\d+ rollback=1 close=1 late=0 reused=1 fault=1", text):
        raise RuntimeError("missing snapshot retirement evidence")
    if "[graph-params] shared-parent rgba=255,37,0,255" not in text:
        raise RuntimeError("missing shared parent readback")
    for expected in ("verified legacy and typed matrix uploads",
                     "verified ordered upload bytes and rollback stride=",
                     "verified shared child credential rejection",
                     "managed rejected materials[2].albedo, index 3 and disposed child",
                     "managed snapshot textures=3,5,7 gain=0.375 weights=11"):
        if "[typed] " + expected not in text:
            raise RuntimeError("缺少强类型参数证据 " + expected)
    for marker in ("delayed SetParam and dictionary retry after release, new writes rejected",
                   "verified rollback bytes and owners, disposed GPUBuffer at Dispatch[1] and Dispatch[0]"):
        if f"[graph-params] {marker}" not in text:
            raise RuntimeError(f"缺少托管参数录制证据 {marker}")
    apis = ("setter", "dictionary")
    expected = {(api, str(run), str(index), rgba) for api in apis for run in range(2)
                for index, rgba in enumerate(("255,37,0,255", "0,103,255,255"))}
    actual = re.findall(r"\[graph-params\] api=(\w+) run=(\d+) output=(\d+) rgba=([\d,]+)", text)
    if len(actual) != len(expected) or set(actual) != expected:
        raise RuntimeError(f"两次托管参数读回不匹配 {actual}")
    pending = {(api, i, flag) for api in apis for i in range(5) for flag in (0, 1)}
    for row in re.finditer(r"\[graph-params\] api=(\w+) round=(\d+) params=(\d+) count=(\d+) "
                           r"build=(\d+) encode=(\d+) payload=(\d+)", text):
        index, flag, count, build, encode, payload = map(int, row.groups()[1:])
        key = row[1], index, flag
        if key not in pending or count != 64 or not build or not payload or encode < payload:
            raise RuntimeError(f"托管参数构造、打包或载荷样本异常 {row[0]}")
        pending.remove(key)
    if pending:
        raise RuntimeError(f"缺少托管参数对照样本 {sorted(pending)}")


def managed_only_game(build, project):
    """Compile a real game against the managed SDK without project-native output."""
    from generate_shader_parameters import run as generate
    source = ROOT / "Test/ShaderParameters/Typed"
    manifest = project / "ShaderParameters.json"
    data = json.loads((source / manifest.name).read_bytes())
    data.pop("nativeOutput")
    manifest.write_text(json.dumps(data), encoding="utf8")
    shutil.copytree(source / "Shaders", project / "Shaders")
    for game_file in (ROOT / "Test/Fixtures/GraphBuilders").glob("*.cs"):
        shutil.copyfile(game_file, project / game_file.name)
    shutil.copyfile(source.parent / "Writers/LegacySceneColor.g.cs", project / "LegacySceneColor.g.cs")
    generate(manifest, build / "bin")
    generate(manifest, build / "bin", check=True)
    sdk = escape(str(build / "bin/Scripting.Managed.dll"))
    csproj = project / "GameScripts.csproj"
    csproj.write_text(f"""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup><TargetFramework>net8.0</TargetFramework></PropertyGroup>
  <ItemGroup>
    <Reference Include="Scripting.Managed"><HintPath>{sdk}</HintPath><Private>false</Private></Reference>
  </ItemGroup>
</Project>""", encoding="utf8")
    subprocess.run(["dotnet", "build", csproj, "-c", "Release", "-p:Platform=AnyCPU", "--nologo", "-v:q"],
                   cwd=project, check=True, timeout=120)
    if list(project.rglob("*.h")):
        raise RuntimeError("托管项目出现原生头")
    print("PASS managed-only generation, --check and GameScripts.dll without project native headers")
    return project / "bin/Release/net8.0/GameScripts.dll"


def run(backend, build, results, native_only, *, bounded=True, game=None):
    mode = "native" if native_only else "combined"
    stem = results / f"{mode}-{backend}"
    report = stem.with_suffix(".json")
    log = stem.with_suffix(".log")
    report.unlink(missing_ok=True)
    env = dict(os.environ, CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1")
    env.pop("CASCADED_GRAPH_PROBE", None)
    env.pop("CASCADED_GAME_ASSEMBLY", None)
    if not native_only:
        game = game or build / "render-fixtures/GraphBuilders/GameScripts.dll"
        env.update(CASCADED_GRAPH_PROBE="1", CASCADED_GAME_ASSEMBLY=str(game.resolve(strict=True)))
    cmd = [build / "bin/GPUBackendTester.exe", "--backend", backend, "--test", TEST,
           "--headless", "1", "--report", report]
    extras = [ROOT / "test_output" / (TEST + suffix) for suffix in (".log", "_validation.log")]
    for extra in extras:
        extra.unlink(missing_ok=True)
    with log.open("wb") as output:
        child = subprocess.run(cmd, cwd=ROOT, env=env, stdout=output, stderr=subprocess.STDOUT, timeout=120)
    text = log.read_text(encoding="utf-8", errors="replace")
    for extra in extras:
        if extra.exists():
            text += "\n" + extra.read_text(encoding="utf-8", errors="replace")
    log.write_text(text, encoding="utf-8")
    print(f"{backend} {mode} {log}")
    for line in text.splitlines():
        for marker in ("[graph-fixture]", "[graph-params]", "[typed]"):
            if marker in line:
                print(line[line.index(marker):])
    cases = json.loads(report.read_text(encoding="utf-8")) if report.exists() else []
    if child.returncode or len(cases) != 1 or cases[0]["name"] != TEST or cases[0]["status"] != "pass":
        raise RuntimeError(f"exit={child.returncode}, report={cases}")
    if not native_only and (re.findall(r"\[CSharpHost\] 托管 Shutdown 返回 (-?\d+)", text) != ["0"]
                            or "Managed shutdown failed:" in text):
        raise RuntimeError("managed shutdown failed or not observed")
    if "verified capacity and atomic rejection" not in text:
        raise RuntimeError("缺少容量提示及损坏记录拒绝验证")
    if "verified D32 occlusion in both draw orders" not in text:
        raise RuntimeError("缺少两种绘制顺序的深度遮挡验证")
    if "verified native transfer and repeated snapshots" not in text:
        raise RuntimeError("缺少原生转移及快照复用验证")
    if not native_only and "verified repeated managed snapshots" not in text:
        raise RuntimeError("缺少独立托管工程两图快照重复执行结果")
    if not native_only and "[graph-fixture] uint32 rejected, time preserved" not in text:
        raise RuntimeError("缺少托管 uint32 写入 float32 被拒及原值保持的验证")
    if not native_only and "[graph-recorder] verified rollback, ownership and collection" not in text:
        raise RuntimeError("缺少托管录制器回滚、资源保活和回收结果")
    if not native_only and "verified snapshot and three byte-identical images" not in text:
        raise RuntimeError("缺少托管快照及三份像素对照结果")
    if not native_only:
        check_handle_names(text, bounded=bounded)
        check_parameters(text)
        if "[graph-upload] verified span copies after GC" not in text:
            raise RuntimeError("缺少跨度复制与 64 位偏移的图内验证")
        samples = re.findall(r"\[graph-upload\] size=(\d+) count=(\d+) pair=(\d+) array=(\d+) span=(\d+)", text)
        if (len(samples) != 15 or {(int(s), int(p)) for s, _, p, _, _ in samples} !=
                {(s, p) for s in (64, 1024, 16384) for p in range(5)} or
                any(int(n) != 64 or int(a) - int(b) < int(s) * int(n) for s, n, _, a, b in samples)):
            raise RuntimeError("跨度上传的托管分配对照不完整或存在额外复制")
    if re.search(r"VUID-|D3D12 ERROR|Validation Error:", text):
        raise RuntimeError("图形 API 诊断，请检查日志")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--managed-only-project", action="store_true", help="在独立 C# 项目生成并运行参数夹具")
    mode.add_argument("--native-only", action="store_true", help="只运行原生基准")
    parser.add_argument("--backend", choices=BACKENDS, help="默认依次验证 Vulkan 和 D3D12")
    parser.add_argument("--build", type=Path, default=ROOT / "out/build/x64-debug")
    parser.add_argument("--results", type=Path, default=ROOT / "tmp/graph-c-results")
    args = parser.parse_args()
    args.results.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(prefix="shader-game-") as work:
        game = managed_only_game(args.build.resolve(), Path(work)) if args.managed_only_project else None
        return exercise(args, game)


def exercise(args, game):
    failed = False
    for backend in (args.backend,) if args.backend else BACKENDS:
        try:
            run(backend, args.build.resolve(), args.results.resolve(), args.native_only, game=game)
        except (RuntimeError, OSError, ValueError, subprocess.TimeoutExpired) as exc:
            print(f"{backend} failed: {exc}", file=sys.stderr)
            failed = True
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
