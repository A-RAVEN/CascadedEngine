#!/usr/bin/env python3
"""对账：被审计接口里的每个纯虚方法，是否都在审计表里有且只有一行。

审计表在 openspec/changes/**/evidence/bindable-audit.md（归档后仍在 **/evidence/ 下，所以用通配找，
不写死某一次 change 的目录名）。接口头与"哪个类算被审计对象"写在本文件的 INTERFACES 里。

退出码：
  0 = 对账通过（接口里的每个纯虚方法在表里都有行，且表里没有多余行，且"不可绑"的行都写了理由）
  1 = 有对不上的地方（缺行 / 僵尸行 / 不可绑却没有理由），逐条打印
  2 = 判据自身失效（找不到审计表或某个接口头），此时退出码 1 没有意义
"""
import argparse
import json
import re
import sys
from pathlib import Path

# Windows 控制台默认不是 UTF-8，中文输出会抛 UnicodeEncodeError 把对账结果吞掉
for _stream in (sys.stdout, sys.stderr):
    if hasattr(_stream, "reconfigure"):
        _stream.reconfigure(encoding="utf-8", errors="replace")

# 被审计接口 → 它所在的头文件（相对仓库根）
# 口径（csharp-native-direct-binding 任务 2.1 换面）：审计覆盖**进入绑定面的公开方法**（含非纯虚
# virtual 与非虚公开成员函数），不再只数纯虚方法；模板方法只在有 `CA_BIND_INSTANTIATE` 声明时计一次
# （生成器按声明展开具体槽，审计按方法名一行）。窗口两个接口维持原样；过渡期桥五个接口随 5.1 退役移出审计面。
INTERFACES = {
    # 本批 2.2（csharp-bindings-namespace-alignment）：对账键 = 完整限定名；值是 (头文件, 短名)。
    # 本批进表的四类原生接口（design D1）
    "graphics_backend::CRenderBackend": ("Interface/RenderInterface/header/CRenderBackend.h", "CRenderBackend"),
    "graphics_backend::IReadbackToken": ("Interface/RenderInterface/header/CRenderBackend.h", "IReadbackToken"),
    "graphics_backend::GPUGraph": ("Interface/RenderInterface/header/GPUGraph.h", "GPUGraph"),
    "graphics_backend::ShaderStruct": ("Interface/RenderInterface/header/ShaderStruct.h", "ShaderStruct"),
    "graphics_backend::GPUTexture": ("Interface/RenderInterface/header/GPUTexture.h", "GPUTexture"),
    # 本批 2.4（design D12）：窗口句柄进表，第五个原生接口
    "graphics_backend::WindowHandle": ("Interface/RenderInterface/header/WindowHandle.h", "WindowHandle"),
    # 7.1（用户 2026-11-10 裁定）：缓冲对象直绑，第六个原生接口
    "graphics_backend::GPUBuffer": ("Interface/RenderInterface/header/GPUBuffer.h", "GPUBuffer"),
    # 窗口（既有）
    "cawindow::IWindow": ("WindowSystem/header/CAWindow/WindowSystem.h", "IWindow"),
    "cawindow::IWindowSystem": ("WindowSystem/header/CAWindow/WindowSystem.h", "IWindowSystem"),
    # 5.1：桥五类退役，审计面不再包含它们（原生五类 + 窗口 + IReadbackToken = 8 个接口）。
    # csharp-reverse-interface-binding 2.3：反向接口（C# 实现 C++）也进审计面。它们的"谁实现"是
    # 托管侧（C# 继承 ResourceBase / ResourceFactoryBase），行必须与头文件里的公开方法逐条对上。
    "resource_management::IResource": ("GeneralResources/header/CAResource/IResource.h", "IResource"),
    "resource_management::IResourceFactory": (
        "GeneralResources/header/CAResource/IResourceFactory.h", "IResourceFactory"),
    # resource-importer-refactor 3.1：导入器双反向接口（拉取式）也进审计面。两者在同一个头里；
    # 公开方法逐条一行（含 Produce / HasNext / NextPath / NextResource）。
    "resource_management::ResourceImporter": (
        "GeneralResources/header/CAResource/ResourceImporter.h", "ResourceImporter"),
    "resource_management::ResourceImporterProductions": (
        "GeneralResources/header/CAResource/ResourceImporter.h", "ResourceImporterProductions"),
    # csharp-resource-asset-foundation 1.5：宿主层门面（C# 调 C++ 的注册表窄面）。它由 C++ 宿主实现，
    # 但审计口径不变（进入绑定面的公开方法逐条一行）；漏了这一项时审计表新增的九行会被判僵尸行。
    "cs_script::IResourceRegistry": (
        "Interface/ScriptHost/header/ScriptHost/IResourceRegistry.h", "IResourceRegistry"),
    # imgui-editor-framework 1.1（design D2）：首批最小绑定切片的 ImGui 门面（引擎 C++ 实现、C# 调）。
    # 5 个方法逐条一行；漏了这一项时审计表新增的五行会被判僵尸行，否则新接口会绕过审计。
    "imgui_display::IImGui": (
        "IMGUIContext/header/IMGUIContext/IImGui.h", "IImGui"),
    # imgui-docking-sceneview 2.1（design D1）：反向帧回调（C# 实现、C++ 每帧调）。1 个方法
    # （OnFrame，void 无参）逐条一行；漏了这一项时审计表新增的反向行会被判僵尸行。
    "imgui_display::IImGuiUI": (
        "IMGUIContext/header/IMGUIContext/IImGuiUI.h", "IImGuiUI"),
    # cef-realtime-web-panel 3.1（design D3）：CEF 面板门面（C++ 实现、C# 调）与反向事件回调
    # （C# 实现、CefWebView 调）。两个接口在同一个头里；24 + 3 条公开方法逐条一行。
    "cef_webview::ICefPanel": (
        "CefWebView/header/CefWebView/ICefPanel.h", "ICefPanel"),
    "cef_webview::ICefPanelCallback": (
        "CefWebView/header/CefWebView/ICefPanel.h", "ICefPanelCallback"),
    # P4 (add-builtin-profiler-capture): 编辑器可选性能采集控制面（仅编入 Scripting.Editor.dll）。
    "cs_script::IProfilerControl": (
        "Interface/ScriptHost/header/ScriptHost/IProfilerControl.h", "IProfilerControl"),
    # CLI-01 (add-engine-command-bus-and-cli): 引擎级通用自注册命令与 CVar 总线门面（进 Scripting.Managed.dll）。
    "cs_script::ICommandBus": (
        "Interface/ScriptHost/header/ScriptHost/ICommandBus.h", "ICommandBus"),
}


def header_of(interface: str) -> str:
    return INTERFACES[interface][0]


def short_of(interface: str) -> str:
    return INTERFACES[interface][1]


HEADER_ROW = "| 接口::方法 |"
# 接口段允许 `::`（本批 2.2：行键 = 完整限定名）。
ROW_RE = re.compile(r"^\|\s*`([A-Za-z_]\w*(?:::[A-Za-z_]\w*)*)::([A-Za-z_]\w*)`\s*\|(.*)$")
# 范围汇总表（文件开头那张）：`| 接口 | 方法条数 | 所在头文件 |` —— 汇总数字必须与头文件实算一致。
SUMMARY_HEADER = "| 接口 | 方法条数 | 所在头文件 |"
SUMMARY_ROW_RE = re.compile(r"^\|\s*`([A-Za-z_]\w*(?:::[A-Za-z_]\w*)*)`\s*\|\s*(\d+)\s*\|")
SUMMARY_TOTAL_RE = re.compile(r"^\|\s*\*\*合计\*\*\s*\|\s*\*\*(\d+)\*\*\s*\|")
COMMENT_RE = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)
CLASS_RE = re.compile(r"\b(?:class|struct)\s+([A-Za-z_]\w*)")
# 一条成员声明 = 从 virtual 到下一个分号（声明内部不含分号）
DECL_RE = re.compile(r"\bvirtual\b([^;]*);", re.S)
# 方法名 = 声明里第一个左括号前面的标识符（参数里的括号在它后面）
NAME_RE = re.compile(r"([A-Za-z_]\w*)\s*\(")
PURE_TAIL_RE = re.compile(r"=\s*0\s*$")


def strip_comments(text: str) -> str:
    """注释里的示例签名会被当成真声明（实测：IReadbackToken 的注释里写着 query，IResource 的注释里
    引用了 Serialize 的原文）—— 先剥注释再解析，否则对账表会被注释喂出假方法名。"""
    return COMMENT_RE.sub("", text)


def find_repo_root(start: Path) -> Path:
    for candidate in [start, *start.parents]:
        if (candidate / "openspec").is_dir() and (candidate / "CACore").is_dir():
            return candidate
    return start


def declaration(text: str, interface: str):
    """Select the qualified definition and only its adjacent binding annotations."""
    token = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|'
                       r'\bnamespace\s+(\w+(?:\s*::\s*\w+)*)\s*\{|'
                       r'\b(?:class|struct)\s+(\w+)\b[^;{}]*\{|[{}]')
    scope = []
    start = depth = None
    for m in token.finditer(text):
        if m[0] == '}':
            if start is not None and depth == len(scope):
                tail = re.match(r'(?:\s*;|\s*CA_BIND_(?:INSTANTIATE|SKIP|INJECT)\s*\([^\n]*\))*',
                                text[m.end():])
                return text[start:m.end()], tail[0]
            if scope:
                scope.pop()
        elif m[0].endswith('{'):
            name = re.sub(r'\s+', '', m[1]) if m[1] else m[2]
            if m[2] and '::'.join([n for n in scope if n] + [name]) == interface:
                start, depth = m.end()-1, len(scope)+1
            scope.append(name)
    raise LookupError(interface)


def header_methods(repo: Path, interface: str):
    """解析接口头，返回该接口**进入绑定面的公开方法名**列表（含重载，按出现顺序）。

    口径（csharp-native-direct-binding 任务 2.1 换面）：非纯虚 virtual 与非虚公开成员函数都算；
    模板方法只在同文件里有 `CA_BIND_INSTANTIATE(方法名, …)` 声明时计一次（生成器按声明展开具体槽，
    审计按方法名一行）；构造函数 / 析构 / 运算符不算。做法与旧版一致：剥注释 → 取类体 → 去掉最外层
    花括号 → 把带实现体的成员换成空声明 → 按访问标号切段 → 只留 public 段里以 `(` 开头的声明。
    `static_assert(true, "CA_BIND(...)")` 这类宏展开行与访问标号不是方法，逐条跳过。
    """
    path = repo / header_of(interface)
    if not path.is_file():
        raise FileNotFoundError(str(path))
    text = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
    body, tail = declaration(text, interface)
    instantiated = set(re.findall(r"CA_BIND_INSTANTIATE\s*\(\s*(\w+)\s*,", body + tail))
    inner = body.strip()
    if inner.startswith("{"):
        inner = inner[1:]
    if inner.endswith("}"):
        inner = inner[:-1]
    # Strip complete inline bodies, including nested control flow. Otherwise calls
    # following an inner block are misidentified as public declarations.
    while True:
        inner, removed = re.subn(r"\{[^{}]*\}", ";", inner)
        if not removed:
            break
    names = []
    decls = []
    visibility = "private"  # class 默认私有；access 标号之前的声明都按默认访问级算
    for segment in re.split(r"\b(public|private|protected)\s*:", inner):
        if segment in ("public", "private", "protected"):
            visibility = segment
            continue
        if visibility != "public":
            continue
        decls.extend(segment.split(";"))
    for decl in decls:
        text_decl = decl.strip()
        if not text_decl or "(" not in text_decl:
            continue
        if text_decl.startswith("static_assert") or text_decl.startswith("CA_"):
            continue
        if text_decl.startswith("template"):
            rest = text_decl[text_decl.find(">") + 1:] if ">" in text_decl else ""
            match = NAME_RE.search(rest)
            if match and match.group(1) in instantiated:
                names.append(match.group(1))
            continue
        if text_decl.startswith(("friend", "using", "typedef", "namespace", "return", "if", "for",
                                 "while", "switch", "else", "do", "case", "catch")):
            continue
        match = NAME_RE.search(text_decl)
        if not match:
            continue
        name = match.group(1)
        if name.startswith("~") or name == short_of(interface) or name in ("if", "for", "while", "switch"):
            continue
        names.append(name)
    return names


SKIP_RE = re.compile(r'CA_BIND_SKIP\s*\(\s*(\w+)\s*,\s*"([^"]*)"\s*\)')


def header_skips(repo: Path, interface: str) -> dict[str, str]:
    """{方法名: 排除理由} —— 从接口头里读 `CA_BIND_SKIP(方法, "理由")`。"""
    # 审计表里出现了**未登记到头文件映射**的接口（典型：新增接口却漏改本文件的 INTERFACES）时，
    # 这里不能 KeyError 崩掉 —— 崩溃只有 traceback，读不到"哪个接口没登记"。返回空表，让主流程
    # 继续走到僵尸行与汇总表那两条判据，按名字点名。
    if interface not in INTERFACES:
        return {}
    path = repo / header_of(interface)
    if not path.is_file():
        return {}
    body, tail = declaration(strip_comments(path.read_text(encoding="utf-8", errors="replace")), interface)
    return {match.group(1): match.group(2) for match in SKIP_RE.finditer(body + tail)}


def table_rows(audit: Path):
    """只解析主表：从 `| 接口::方法 |` 表头开始，到下一个 `## ` 标题为止。"""
    lines = audit.read_text(encoding="utf-8", errors="replace").splitlines()
    try:
        begin = next(i for i, line in enumerate(lines) if line.startswith(HEADER_ROW))
    except StopIteration:
        raise LookupError("主表表头（| 接口::方法 |）")
    rows = []
    for line in lines[begin + 1 :]:
        if line.startswith("## "):
            break
        if not line.startswith("|"):
            continue
        if set(line.replace("|", "").replace("-", "").strip()) == set():
            continue  # 分隔行
        m = ROW_RE.match(line)
        if not m:
            continue
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        rows.append(
            {
                "interface": m.group(1),
                "method": m.group(2),
                "cells": cells,
                "line": line,
            }
        )
    return rows


def summary_rows(audit: Path):
    """解析范围汇总表：返回 ({接口: 条数}, 合计 或 None)。找不到表头返回 (None, None)。

    这张表在前几轮里**只是文字**：脚本不读它，于是"新增了接口却忘了改合计"照样全绿
    （csharp-render-backend-triangle 任务 1.1 要求用头文件实算数字核对它）。
    """
    lines = audit.read_text(encoding="utf-8", errors="replace").splitlines()
    try:
        begin = next(i for i, line in enumerate(lines) if line.startswith(SUMMARY_HEADER))
    except StopIteration:
        return None, None
    counts: dict[str, int] = {}
    total = None
    for line in lines[begin + 1 :]:
        if line.startswith("## "):
            break
        match = SUMMARY_ROW_RE.match(line)
        if match:
            counts[match.group(1)] = int(match.group(2))
            continue
        match = SUMMARY_TOTAL_RE.match(line)
        if match:
            total = int(match.group(1))
            continue
        if line.startswith("|") and not set(line.replace("|", "").replace("-", "").strip()):
            continue
        if line.startswith("|") and "方法条数" in line:
            continue
        if not line.startswith("|"):
            break
    return counts, total


def main() -> int:
    parser = argparse.ArgumentParser(description="对账可绑定面审计表与接口头里的纯虚方法")
    parser.add_argument("--list", action="store_true", help="打印逐条对账结果")
    parser.add_argument("--json", dest="json_mode", action="store_true", help="机器可读输出（给绑定发射器用）")
    args = parser.parse_args()

    repo = find_repo_root(Path(__file__).resolve())
    audits = sorted(repo.glob("openspec/changes/*/evidence/bindable-audit.md")) + sorted(
        repo.glob("openspec/changes/archive/*/evidence/bindable-audit.md")
    )
    if not audits:
        print("找不到审计表 openspec/changes/**/evidence/bindable-audit.md —— 判据自身失效", file=sys.stderr)
        return 2
    if len(audits) > 1:
        print("找到多份审计表，无法判断以哪份为准：", file=sys.stderr)
        for audit in audits:
            print("  " + str(audit.relative_to(repo)), file=sys.stderr)
        return 2
    audit = audits[0]

    problems = []
    expected = {}  # (interface, method) -> 次数
    method_counts: dict[str, int] = {}
    try:
        for interface in INTERFACES:
            methods = header_methods(repo, interface)
            if not methods:
                problems.append(f"{interface}：头文件里解析到 0 个纯虚方法 —— 判据自身可能失效")
            method_counts[interface] = len(methods)
            for method in methods:
                key = (interface, method)
                expected[key] = expected.get(key, 0) + 1
    except FileNotFoundError as exc:
        print(f"找不到接口头：{exc} —— 判据自身失效", file=sys.stderr)
        return 2
    except LookupError as exc:
        print(f"头文件里找不到类 {exc} —— 判据自身失效", file=sys.stderr)
        return 2

    try:
        rows = table_rows(audit)
    except LookupError as exc:
        print(f"审计表结构不对，找不到 {exc} —— 判据自身失效", file=sys.stderr)
        return 2

    actual = {}
    skips_cache: dict[str, dict[str, str]] = {}
    for row in rows:
        key = (row["interface"], row["method"])
        actual[key] = actual.get(key, 0) + 1
        if key not in expected:
            problems.append(
                f"僵尸行：审计表第里出现了接口中不存在的方法 {row['interface']}::{row['method']}"
            )
        # "不可绑" 必须在"理由或建议"列给出理由（不许留空或只写占位符）
        if len(row["cells"]) >= 7 and row["cells"][5] == "**不可绑**":
            reason = row["cells"][6].strip()
            if len(reason) < 8 or reason in {"—", "-", "无"}:
                problems.append(
                    f"不可绑但没有理由或建议：{row['interface']}::{row['method']}"
                )
        # 表里说"可绑"、代码里却被 CA_BIND_SKIP 排除 ⇒ 理由必须写"本轮未实现"。
        # 这一条守的是"把范围裁剪伪装成形状规则"：拿 ①–④ 当借口（语义越界之类）却不说
        # 这一轮没做，读表的人就分不清"永远绑不了"和"这轮没做"。
        if len(row["cells"]) >= 7 and row["cells"][5] == "可绑":
            if row["interface"] not in skips_cache:
                skips_cache[row["interface"]] = header_skips(repo, row["interface"])
            skip_reason = skips_cache[row["interface"]].get(row["method"])
            if skip_reason is not None and "本轮未实现" not in skip_reason:
                problems.append(
                    f"可绑却被排除、理由里却没写「本轮未实现」："
                    f"{row['interface']}::{row['method']} —— 现有理由：{skip_reason}"
                )

    missing = []
    for key, count in expected.items():
        have = actual.get(key, 0)
        if have < count:
            missing.append(f"{key[0]}::{key[1]}（头文件 {count} 条、表里 {have} 条）")
    if missing:
        problems.append("缺少审计行：" + "；".join(missing))

    # 重复行：超过头文件条数的部分就是重复登记（重载按头文件条数逐条放行 ——
    # `CRenderBackend::Readback` 本来就是两条，一刀切按方法名查重会把合法重载判红）。
    for key, count in expected.items():
        have = actual.get(key, 0)
        if have > count:
            problems.append(
                f"重复审计行：{key[0]}::{key[1]} 头文件 {count} 条、表里 {have} 条"
            )

    # 范围汇总表必须与头文件实算数字一致（任务 1.1）：只加行不改合计、或漏写新接口都是失败。
    summary_counts, summary_total = summary_rows(audit)
    if summary_counts is None:
        problems.append("找不到范围汇总表（| 接口 | 方法条数 | 所在头文件 |）—— 无法用头文件实算数字核对汇总")
    else:
        for interface, computed in method_counts.items():
            if interface not in summary_counts:
                problems.append(f"汇总表缺少接口 {interface} 的方法条数（头文件实算 {computed}）")
            elif summary_counts[interface] != computed:
                problems.append(
                    f"汇总表数字不符：{interface} 写 {summary_counts[interface]}、头文件实算 {computed}"
                )
        extras = sorted(set(summary_counts) - set(method_counts))
        if extras:
            problems.append("汇总表里有未登记到头文件映射的接口：" + "、".join(extras))
        if summary_total is None:
            problems.append("汇总表缺少 `| **合计** | **N** | |` 一行")
        elif summary_total != sum(expected.values()):
            problems.append(
                f"汇总表合计不符：写 {summary_total}、头文件实算 {sum(expected.values())}"
            )

    if args.list:
        print("逐条对账（接口::方法 → 头文件条数 / 表里条数）")
        for key in sorted(set(expected) | set(actual)):
            print(
                f"  {key[0]}::{key[1]} → {expected.get(key, 0)} / {actual.get(key, 0)}"
            )

    total_expected = sum(expected.values())
    if args.json_mode:
        # 给 CodeGen 的绑定发射器用（任务 2.7）：它不能 import Python，只能拿子进程的输出去比对。
        # 字段含义：methods = 头文件里存在、**必须有审计结论**的方法（"接口::方法"）；
        # problems = 对账发现的问题，非空即非零退出；ok = 是否全绿。
        payload = {
            "interfaces": list(INTERFACES),
            "methods": sorted(f"{key[0]}::{key[1]}" for key in expected),
            "total": total_expected,
            "problems": problems,
            "ok": not problems,
        }
        print(json.dumps(payload, ensure_ascii=False))
        return 0 if not problems else 1

    print(
        f"扫描 {len(INTERFACES)} 个接口、对账 {total_expected} 条方法、命中 {len(problems)} 处问题"
        f"（审计表：{audit.relative_to(repo)}）"
    )
    for problem in problems:
        print("  ✗ " + problem)
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
