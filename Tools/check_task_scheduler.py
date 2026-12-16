"""Run native CPU scheduler cases in isolated, time-limited processes."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
CASES = ("common", "dedicated", "external", "handoff", "event-late", "event-early",
         "event-frame", "batches", "mixed", "selection", "nested", "split-dependency", "executors")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path,
                        default=ROOT / "out/build/x64-debug/bin/TaskSchedulerTests.exe")
    parser.add_argument("--timeout", type=int, default=12, help="seconds per case")
    parser.add_argument("--lifecycle", action="store_true",
                        help="also run startup budgets and the TaskLifecycle fixture")
    parser.add_argument("cases", nargs="*", help="case names (default: all)")
    args = parser.parse_args()
    exe = args.exe.resolve()
    if not exe.is_file() or args.timeout <= 0 or set(args.cases) - set(CASES):
        parser.error("supply a built executable, positive timeout and known cases")
    failed = False
    jobs = [(case, [exe, case], None) for case in args.cases or CASES]
    if args.lifecycle:
        jobs += [(f"budget-{n}", [exe, "budget"], n) for n in (None, 0, 1, 4, 8)]
        jobs.append(("lifecycle", [exe.with_name("TaskLifecycle.exe")], None))
    for case, command, budget in jobs:
        env = os.environ.copy()
        env.pop("CASCADED_WORKERS", None)
        if budget is not None:
            env["CASCADED_WORKERS"] = str(budget)
        try:
            run = subprocess.run(command, cwd=exe.parent, env=env, stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, timeout=args.timeout)
            output = run.stdout
            result = "pass" if run.returncode == 0 else f"exit {run.returncode}"
        except subprocess.TimeoutExpired as exc:
            output = exc.stdout or b""
            result = "timeout"
        print(f"{case}: {result}", flush=True)
        if result != "pass":
            sys.stdout.buffer.write(output[-4096:])
            sys.stdout.buffer.flush()
            failed = True
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
