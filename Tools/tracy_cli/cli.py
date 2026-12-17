"""Record an editor session or analyze existing Tracy CPU zones."""
import argparse
import json
import math
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]


class Usage(ValueError):
    pass


class Parser(argparse.ArgumentParser):
    def error(self, message):
        raise Usage(message)


def parser():
    root = Parser(description=__doc__, allow_abbrev=False)
    commands = root.add_subparsers(dest="command", required=True)
    for name, help_text in [
        ("capture", "Record the interactive Windows editor"),
        ("report", "Report CPU zones and Present intervals"),
        ("spikes", "Locate long Present intervals"),
        ("compare", "Compare two traces, optionally enforcing a P95 budget"),
    ]:
        p = commands.add_parser(name, help=help_text, allow_abbrev=False)
        p.add_argument("--json", action="store_true", help="Only print versioned JSON to stdout")
        p.add_argument("--tools", type=Path, default=ROOT / "tmp/tracy/bin")
        if name == "capture":
            p.add_argument("--editor", action="store_true", required=True)
            p.add_argument("--build", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo")
            p.add_argument("--output", type=Path)
            p.add_argument("--duration", type=int, default=30, help="Seconds after readiness, 1..120")
            p.add_argument("--backend", choices=("vulkan", "d3d12"), default="vulkan")
        else:
            p.add_argument("trace", type=Path)
            p.add_argument("--warmup", type=int, default=60, help="Number of initial Presents to skip in the second summary")
        if name == "spikes":
            p.add_argument("--threshold", type=float, default=16.67, help="Strict lower bound in ms")
        if name == "compare":
            p.add_argument("after", type=Path)
            p.add_argument("--max-p95-increase-pct", type=float)
    return root


def run(args):
    from .analysis import analyze, compare
    args.tools = args.tools.resolve()
    if args.command == "capture":
        if not 1 <= args.duration <= 120:
            raise Usage("--duration must be 1..120 seconds")
        from .capture import capture
        return capture(args)
    if args.warmup < 0:
        raise Usage("--warmup must be non-negative")
    threshold = getattr(args, "threshold", None)
    budget = getattr(args, "max_p95_increase_pct", None)
    for value in (threshold, budget):
        if value is not None and (not math.isfinite(value) or value < 0):
            raise Usage("threshold and budget must be finite and non-negative")
    first = analyze(args.trace, args.tools, args.warmup, threshold)
    if args.command != "compare":
        return 0, first
    second = analyze(args.after, args.tools, args.warmup)
    return compare(first, second, budget)


def brief(result):
    print(result["command"], result["status"])
    if "error" in result:
        print(result["error"])
    if "trace" in result:
        print(result["trace"])
    if "intervals" in result:
        for label, row in result["intervals"].items():
            print(f"CPU Present {label}: N={row['n']} mean={row['mean']} P95={row['p95']} max={row['max']} ms")
        for note in result["warnings"]:
            print(note)
        if "spikes" in result:
            print(f"{len(result['spikes'])} intervals > {result['threshold']} ms")
            for item in result["spikes"][:10]:
                print(f"#{item['frame']} {item['phase']} {item['duration']:.3f} ms",
                      [(c["name"], round(c["ms"], 3)) for c in item["contributions"][:4]],
                      f"uncovered={item['uncovered']:.3f} ms")
        else:
            print("Top CPU zones by total ms (including children)")
            for z in sorted(result["zones"], key=lambda z: -z["total"])[:15]:
                print(f"{z['thread']} {z['name']} n={z['n']} total={z['total']} self={z['self']} p95={z['p95']}")
    if "changes" in result:
        print("CPU Present P95 after warmup (ms)", result["changes"]["afterWarmup"]["p95"])
        for reason in result["reasons"]:
            print(reason)


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")
    command = sys.argv[1] if len(sys.argv) > 1 else None
    try:
        args = parser().parse_args()
        code, data = run(args)
    except (Usage, ValueError, OSError, RuntimeError, subprocess.SubprocessError, KeyboardInterrupt) as exc:
        code = 2 if isinstance(exc, Usage) else 1
        data = {"error": str(exc) or type(exc).__name__}
    result = dict(schemaVersion=1, command=command, status=["ok", "error", "invalid", "regression", "inconclusive"][code],
                  units="ms", **data)
    if "--json" in sys.argv[1:]:
        print(json.dumps(result, allow_nan=False, ensure_ascii=False))
    else:
        brief(result)
    return code
