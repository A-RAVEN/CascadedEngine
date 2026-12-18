"""Check production render dependencies and external frame ownership without starting the editor."""
import argparse
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
RENDER = ("Interface/RenderInterface", "VulkanRenderBackendNew", "D3D12RenderBackend")
ROOTS = (*RENDER, "CefWebView")
BROWSER = re.compile(r"\b(?:\w*Cef(?:Frame|WebView|ExternalMemory|Browser|Panel)\w*|CEF|cef_\w+|OnAcceleratedPaint|CASCADED_CEF_\w*|cef\w*\.h|libcef\w*)\b|CefWebView/|[/\\]cef[/\\]", re.I)
PRIVATE = re.compile(r"(?:VulkanRenderBackend|D3D12RenderBackend|RenderBackend_(?:Vulkan|D3D12)|"
                     r"\b(?:VkDevice|VkImage|ID3D1[12]\w*|D3D11CreateDevice|d3d11(?:_\d+)?\.h|vkQueueSubmit|ICefFrameSink\w*|CefFrameCopyProbe)\b|"
                     r"GraphAccess\s*\(|SetResourceState\s*\(|ApplyResourceState\s*\(|WaitIdle\s*\(|"
                     r"\bm_Graph(?:Execution|Submission)Mutex\b)")


def sources(revision):
    if revision:
        files = subprocess.check_output(["git", "ls-tree", "-r", "--name-only", revision, "--", *ROOTS],
                                        cwd=ROOT, text=True).splitlines()
    else:
        files = (p.relative_to(ROOT).as_posix() for root in ROOTS for p in (ROOT / root).rglob("*") if p.is_file())
    for name in files:
        if Path(name).suffix.lower() not in {".h", ".hpp", ".inl", ".c", ".cpp", ".inc", ".cmake"} and not name.lower().endswith("/cmakelists.txt"):
            continue
        content = (subprocess.check_output(["git", "show", revision + ":" + name], cwd=ROOT)
                   if revision else (ROOT / name).read_bytes())
        yield name, content.decode("utf-8-sig", errors="replace")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--revision", help="Inspect a committed tree instead of the working tree")
    args = parser.parse_args()
    if args.revision and not re.fullmatch("[0-9a-fA-F]{7,40}", args.revision):
        parser.error("expected a git object id")
    failures = {}
    calls = set()
    count = 0
    for name, content in sources(args.revision):
        count += 1
        adapter = name.startswith("CefWebView/")
        rule = PRIVATE if adapter else BROWSER
        if not adapter and BROWSER.search(name):
            failures[name] = "browser-specific path"
        for number, line in enumerate(content.splitlines(), 1):
            code = line.partition("//")[0].strip()
            if not code or code.startswith(("*", "/*", "# ")):
                continue
            match = rule.search(code)
            if match:
                failures.setdefault(name, f"{number}: {match.group()}")
            if adapter:
                calls.update(re.findall(r"\b(CopyExternalTexture|ExecuteGraphTracked)\s*\(", code))
    if calls != {"CopyExternalTexture", "ExecuteGraphTracked"}:
        failures["CefWebView"] = "expected public graph recording and tracked submission"
    for path, issue in sorted(failures.items()):
        print(f"{path}: {issue}")
    print(f"{count} production files, {len(failures)} boundary violations")
    return int(bool(failures) or not count)


if __name__ == "__main__":
    sys.exit(main())
