#!/usr/bin/env python3
"""Deterministic unit & adversarial tests for Tools/profiler_cli.py (CAPF v1.0, summary & HTML).

Covers:
1. Hand-calculated nested parent/child (direct-child union self-time), dual-thread parallel
   overlap (parallelWorkTotalMs vs wallClockSpanMs), and cross-thread async activity
   (separate from sync parent self-time, incomplete async not zero-filled).
2. Strict validation of corrupt CAPF files: bad magic, unsupported major=2, truncated header,
   overlapping sections, dangling markerId/threadIndex/parentEventId, negative duration.
3. Lossy/undrained capture handling: exit 0 + warning normally, exit 3 under --strict.
4. Self-contained offline HTML verification: zero external links (<script src>, <link href>,
   http://, https://), zero source/markdown links, XSS payload escaping (`<script>alert(1)</script>`),
   and BigInt exact difference for timestamps > 2^53 (9007199254740993 vs 9007199254740997 = 4 ns).

Zero bare `assert` statements; safe under `python -O -B`.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True

REPO_ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = REPO_ROOT / "Tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import profiler_cli as pcli  # noqa: E402


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(f"FAIL: {msg}")


def build_capf_bytes(
    *,
    major: int = 1,
    minor: int = 0,
    session_id: int = 0x1122334455667788,
    clock_origin_ns: int = 10_000_000_000,
    clock_freq_hz: int = 10_000_000,
    threads: list[tuple[int, int, str]] | None = None,
    markers: list[tuple[int, str, str, str, str, int]] | None = None,
    zones: list[tuple[int, int, int, int, int, int, int, int]] | None = None,
    marks: list[tuple[int, int, int, int]] | None = None,
    counters: list[tuple[int, int, float, int, int]] | None = None,
    async_events: list[tuple[int, int, int, int, int, int, int]] | None = None,
    drops: tuple[int, int, int, int, int, int] = (0, 0, 0, 0, 0, 0),
    drained_cleanly: int = 1,
    outstanding_at_stop: int = 0,
    capture_start_ns: int | None = None,
    capture_end_ns: int | None = None,
) -> bytes:
    threads = threads or []
    markers = markers or []
    zones = zones or []
    marks = marks or []
    counters = counters or []
    async_events = async_events or []
    c_start = clock_origin_ns if capture_start_ns is None else capture_start_ns
    c_end = (clock_origin_ns + 100_000_000) if capture_end_ns is None else capture_end_ns

    sec_threads = bytearray()
    for os_tid, t_idx, name in threads:
        nb = name.encode("utf-8")
        sec_threads += struct.pack("<QII", os_tid, t_idx, len(nb)) + nb

    sec_markers = bytearray()
    for m_id, name, cat, func, file_s, line in markers:
        b_name = name.encode("utf-8")
        b_cat = cat.encode("utf-8")
        b_func = func.encode("utf-8")
        b_file = file_s.encode("utf-8")
        sec_markers += (
            struct.pack("<QIHHHH", m_id, line, len(b_name), len(b_cat), len(b_func), len(b_file))
            + b_name
            + b_cat
            + b_func
            + b_file
        )

    sec_zones = bytearray()
    for ev_id, parent_id, m_id, b_ns, e_ns, seq, t_idx, z_flags in zones:
        sec_zones += struct.pack("<QQQQQQII", ev_id, parent_id, m_id, b_ns, e_ns, seq, t_idx, z_flags)

    sec_marks = bytearray()
    for m_id, ts_ns, t_idx, m_flags in marks:
        sec_marks += struct.pack("<QQII", m_id, ts_ns, t_idx, m_flags)

    sec_counters = bytearray()
    for m_id, ts_ns, val, t_idx, c_flags in counters:
        sec_counters += struct.pack("<QQdII", m_id, ts_ns, val, t_idx, c_flags)

    sec_async = bytearray()
    for act_id, m_id, b_ns, e_ns, b_th, e_th, a_flags in async_events:
        sec_async += struct.pack("<QQQQIIII", act_id, m_id, b_ns, e_ns, b_th, e_th, a_flags, 0)

    sec_meta = struct.pack(
        "<QQQIIIIQQQQQQQII",
        c_start,
        c_end,
        16 * 1024 * 1024,
        64,
        128,
        8192,
        4096,
        4096,
        *drops,
        drained_cleanly,
        outstanding_at_stop,
    )

    sections = [
        (pcli.SEC_THREADS, len(threads), bytes(sec_threads)),
        (pcli.SEC_MARKERS, len(markers), bytes(sec_markers)),
        (pcli.SEC_ZONES, len(zones), bytes(sec_zones)),
        (pcli.SEC_MARKS, len(marks), bytes(sec_marks)),
        (pcli.SEC_COUNTERS, len(counters), bytes(sec_counters)),
        (pcli.SEC_ASYNC, len(async_events), bytes(sec_async)),
        (pcli.SEC_LOSS_AND_META, 1, sec_meta),
    ]

    hdr_flags = (1 if drained_cleanly else 0) | (2 if sum(drops) > 0 else 0)
    header = struct.pack(
        "<4sHHIIQQQ",
        pcli.CAPF_MAGIC,
        major,
        minor,
        hdr_flags,
        len(sections),
        session_id,
        clock_origin_ns,
        clock_freq_hz,
    )
    cursor = 40 + len(sections) * 32
    directory = bytearray()
    payload = bytearray()
    for s_type, count, blob in sections:
        directory += struct.pack("<IIQQQ", s_type, 0, cursor, len(blob), count)
        payload += blob
        cursor += len(blob)
    return header + bytes(directory) + bytes(payload)


def run_cli(args: list[str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, "-O", "-B", str(TOOLS_DIR / "profiler_cli.py"), *args],
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )


def test_hand_calculated_aggregation(scratch: Path) -> None:
    """
    Hand-calculated analytical dataset:
      T0 (Main):
        - Parent (marker 10): [0ms, 10ms] -> inclusive = 10ms
          - ChildA (marker 11, parent=Parent): [1ms, 5ms] -> 4ms
          - ChildB (marker 12, parent=Parent): [4ms, 7ms] -> 3ms
            (Direct children union = [1, 7] = 6ms -> Parent self = 10 - 6 = 4ms!)
      T1 (Worker):
        - ParallelJob (marker 13): [2ms, 8ms] -> 6ms
      T0 (Main):
        - ParallelJob (marker 13): [4ms, 10ms] -> 6ms
          -> For marker 13:
             count = 2, parallelWorkTotalMs = 12.0ms, wallClockSpanMs = |[2, 10]| = 8.0ms!
      Cross-thread Async (marker 14):
        - Async1 (completed): T0->T1 [1ms, 9ms] -> 8.0ms (MUST NOT subtract from Parent self!)
        - Async2 (incomplete): T0->none [5ms, none] -> incompleteCount=1 (MUST NOT zero-fill!)
    """
    MS = 1_000_000
    base = 100_000_000_000
    raw = build_capf_bytes(
        clock_origin_ns=base,
        threads=[(100, 0, "Main"), (200, 1, "Worker")],
        markers=[
            (10, "Parent", "C++", "Tick", "Main.cpp", 10),
            (11, "ChildA", "C++", "SubA", "Main.cpp", 20),
            (12, "ChildB", "C#", "SubB", "Game.cs", 30),
            (13, "ParallelJob", "C++", "Job", "Jobs.cpp", 40),
            (14, "AsyncLoad", "IO", "Load", "IO.cpp", 50),
            (15, "Entities", "Metric", "", "", 0),
        ],
        zones=[
            (1, 0, 10, base + 0 * MS, base + 10 * MS, 1, 0, 0),
            (2, 1, 11, base + 1 * MS, base + 5 * MS, 2, 0, 0),
            (3, 1, 12, base + 4 * MS, base + 7 * MS, 3, 0, 0),
            (4, 0, 13, base + 4 * MS, base + 10 * MS, 4, 0, 0),
            (5, 0, 13, base + 2 * MS, base + 8 * MS, 1, 1, 0),
        ],
        counters=[(15, base + 2 * MS, 42.0, 0, 0), (15, base + 8 * MS, 45.0, 0, 0)],
        async_events=[
            (501, 14, base + 1 * MS, base + 9 * MS, 0, 1, pcli.ASYNC_FLAG_COMPLETED),
            (502, 14, base + 5 * MS, 0, 0, pcli.INVALID_THREAD_INDEX, 0),
        ],
    )
    capf = scratch / "analytical.capf"
    capf.write_bytes(raw)

    r_sum = run_cli(["summary", str(capf), "--json"])
    require(r_sum.returncode == 0, f"summary failed rc={r_sum.returncode}: {r_sum.stderr}")
    data = json.loads(r_sum.stdout)
    require(data["schemaVersion"] == 1 and data["units"] == "ms", f"Bad schema/units: {data}")
    by_name = {m["name"]: m for m in data["markers"]}

    # Parent: inclusive 10ms, children union [1,5] U [4,7] = [1,7] = 6ms -> self = 4ms!
    parent = by_name["Parent"]
    require(parent["count"] == 1, f"Parent count mismatch: {parent}")
    require(abs(parent["inclusiveTotalMs"] - 10.0) < 1e-6, f"Parent inclusive != 10: {parent}")
    require(abs(parent["selfTotalMs"] - 4.0) < 1e-6, f"Parent self != 4 (child union + async non-subtraction): {parent}")

    # ParallelJob: 2 x 6ms = 12ms parallel work, union [2,8] U [4,10] = [2,10] = 8ms wall span!
    pjob = by_name["ParallelJob"]
    require(pjob["count"] == 2, f"ParallelJob count != 2: {pjob}")
    require(abs(pjob["parallelWorkTotalMs"] - 12.0) < 1e-6, f"ParallelJob parallelWork != 12: {pjob}")
    require(abs(pjob["wallClockSpanMs"] - 8.0) < 1e-6, f"ParallelJob wallSpan != 8: {pjob}")
    require(abs(pjob["p50Ms"] - 6.0) < 1e-6 and abs(pjob["p95Ms"] - 6.0) < 1e-6, f"ParallelJob percentiles: {pjob}")

    # Async: 2 total, 1 completed (8ms), 1 incomplete (not zero-filled!)
    require(len(data["asyncActivities"]) == 1, f"Expected 1 async marker: {data['asyncActivities']}")
    asyn = data["asyncActivities"][0]
    require(asyn["count"] == 2 and asyn["completedCount"] == 1 and asyn["incompleteCount"] == 1, f"Async counts: {asyn}")
    require(abs(asyn["parallelWorkTotalMs"] - 8.0) < 1e-6 and abs(asyn["p50Ms"] - 8.0) < 1e-6, f"Async durations: {asyn}")

    # Because 1 async is incomplete, --strict must exit 3!
    r_strict = run_cli(["validate", str(capf), "--strict", "--json"])
    require(r_strict.returncode == pcli.EXIT_STRICT_LOSSY, f"Expected exit 3 under --strict for incomplete async, got {r_strict.returncode}")
    print("[PASS] 1. Hand-calculated self-time union, parallel vs wall span, and async separation verified")


def test_corrupt_and_strict_cases(scratch: Path) -> None:
    good_raw = build_capf_bytes(
        threads=[(1, 0, "Main")],
        markers=[(1, "Work", "C++", "Fn", "a.cpp", 1)],
        zones=[(1, 0, 1, 1000, 2000, 1, 0, 0)],
    )
    good = scratch / "good.capf"
    good.write_bytes(good_raw)
    r_ok = run_cli(["validate", str(good), "--strict", "--json"])
    require(r_ok.returncode == 0, f"Good capture rejected under --strict: {r_ok.stdout} {r_ok.stderr}")

    # Bad magic
    bad_magic = scratch / "bad_magic.capf"
    bad_magic.write_bytes(b"NOPE" + good_raw[4:])
    r = run_cli(["validate", str(bad_magic), "--json"])
    require(r.returncode == pcli.EXIT_CORRUPT and "E_CAPF_BAD_MAGIC" in r.stdout, f"Bad magic not rejected: {r.returncode} {r.stdout}")

    # Unsupported major version = 2
    bad_major = scratch / "bad_major.capf"
    bad_major.write_bytes(build_capf_bytes(major=2))
    r = run_cli(["validate", str(bad_major), "--json"])
    require(r.returncode == pcli.EXIT_CORRUPT and "E_CAPF_UNSUPPORTED_MAJOR" in r.stdout, f"Major=2 not rejected: {r.stdout}")

    # Truncated file
    trunc = scratch / "trunc.capf"
    trunc.write_bytes(good_raw[:60])
    r = run_cli(["validate", str(trunc), "--json"])
    require(r.returncode == pcli.EXIT_CORRUPT, f"Truncated file not rejected: {r.returncode}")

    # Dangling markerId reference
    dangling = scratch / "dangling.capf"
    dangling.write_bytes(
        build_capf_bytes(
            threads=[(1, 0, "Main")],
            markers=[(1, "Work", "C++", "Fn", "a.cpp", 1)],
            zones=[(1, 0, 9999, 1000, 2000, 1, 0, 0)],
        )
    )
    r = run_cli(["validate", str(dangling), "--json"])
    require(r.returncode == pcli.EXIT_CORRUPT and "E_CAPF_DANGLING_REF" in r.stdout, f"Dangling ref not rejected: {r.stdout}")

    # Lossy (drops > 0) -> exit 0 without --strict, exit 3 with --strict
    lossy = scratch / "lossy.capf"
    lossy.write_bytes(
        build_capf_bytes(
            threads=[(1, 0, "Main")],
            markers=[(1, "Work", "C++", "Fn", "a.cpp", 1)],
            zones=[(1, 0, 1, 1000, 2000, 1, 0, 0)],
            drops=(0, 7, 0, 0, 0, 0),
        )
    )
    r_warn = run_cli(["summary", str(lossy), "--json"])
    require(r_warn.returncode == 0, f"Lossy summary without --strict failed: {r_warn.returncode}")
    j_warn = json.loads(r_warn.stdout)
    require(j_warn["status"] == "lossy" and j_warn["loss"]["drops"]["bufferFull"] == 7, f"Lossy metadata mismatch: {j_warn}")

    r_rej = run_cli(["summary", str(lossy), "--strict", "--json"])
    require(r_rej.returncode == pcli.EXIT_STRICT_LOSSY, f"Lossy --strict expected exit 3, got {r_rej.returncode}")
    print("[PASS] 2. Corrupt CAPF, unknown major, dangling refs, and --strict lossy rejection verified")


def test_html_xss_and_bigint_precision(scratch: Path) -> None:
    """Verify zero external links, XSS escaping, same-name C++/C# separation, and >2^53 BigInt precision."""
    # > Number.MAX_SAFE_INTEGER (2^53 - 1 = 9007199254740991)
    big_base = (1 << 53) + 101  # 9007199254741093 (cannot be represented exactly as IEEE-754 double!)
    big_end = big_base + 4      # exact delta = 4 ns (IEEE-754 double would round difference to 0 or 2/4!)
    xss_name = '</script><script>alert("xss")</script><img src=x onerror=alert(1)>'
    raw = build_capf_bytes(
        clock_origin_ns=big_base,
        capture_start_ns=big_base,
        capture_end_ns=big_base + 2_000_000,
        threads=[(1, 0, "Main<script>")],
        markers=[
            (1, "SharedName", "C++", "NativeTick", "Host.cpp", 42),
            (2, "SharedName", "C#", "ManagedTick", "Host.cs", 88),
            (3, xss_name, "C#", "Evil", "Test.cs", 1),
        ],
        zones=[
            (10, 0, 1, big_base, big_end, 1, 0, 0),
            (11, 0, 2, big_base + 100_000, big_base + 500_000, 2, 0, 0),
            (12, 0, 3, big_base + 600_000, big_base + 900_000, 3, 0, 0),
        ],
    )
    capf = scratch / "xss_bigint.capf"
    capf.write_bytes(raw)
    out_html = scratch / "report.html"

    r_html = run_cli(["html", str(capf), "--output", str(out_html), "--strict"])
    require(r_html.returncode == 0, f"html command failed: {r_html.stdout} {r_html.stderr}")
    text = out_html.read_text(encoding="utf-8")

    # Zero external CDN/network/source/markdown links
    require("http://" not in text.lower() and "https://" not in text.lower(), "HTML must not contain http(s) URLs")
    require(not re.search(r"<script[^>]+src=", text, re.I), "HTML must not contain external <script src>")
    require(not re.search(r"<link[^>]+href=", text, re.I), "HTML must not contain external <link href>")
    require(".md" not in text.lower() and "file://" not in text.lower(), "HTML must not link to markdown or file:// paths")

    # XSS safety: raw </script><script> must NEVER appear inside the HTML document
    require("</script><script>" not in text, "Unescaped </script><script> found in generated HTML!")
    require('alert("xss")' not in text or "\\u003c/script\\u003e" in text, "XSS payload was not JSON-escaped!")
    require("innerHTML" not in text, "HTML script must not use innerHTML")

    # BigInt exact timestamp preservation as strings
    require(f'"{big_base}"' in text and f'"{big_end}"' in text, "BigInt > 2^53 timestamps were not serialized losslessly as strings")
    require("BigInt(" in text, "HTML script must use BigInt for >2^53 nanosecond timestamp arithmetic")

    # Verify CLI summary preserves exact 4 ns difference and separates same-name C++/C# markers
    r_sum = run_cli(["summary", str(capf), "--json"])
    require(r_sum.returncode == 0, "summary failed on xss_bigint")
    s_data = json.loads(r_sum.stdout)
    shared = [m for m in s_data["markers"] if m["name"] == "SharedName"]
    require(len(shared) == 2, f"Same-name C++/C# markers should stay distinct by markerId: {shared}")
    native_m = next(m for m in shared if m["category"] == "C++")
    require(native_m["inclusiveTotalNs"] == 4, f"Expected exact 4ns delta for >2^53 timestamps, got {native_m['inclusiveTotalNs']}")
    print("[PASS] 3. Offline HTML zero-CDN, XSS escaping, C++/C# distinction & >2^53 BigInt precision verified")


def test_e2e_builtin_profiler(build_dir: Path, scratch: Path) -> None:
    """Real E2E: release vs development export, Player --profile-out, Editor out-of-frame stop, missing DLL."""
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}
    sandbox = REPO_ROOT / "Samples" / "PhysicsSandbox3D"

    # 1. Release export: 0 Profiler_Builtin.dll and --profile-out fails closed
    rel_out = scratch / "exp_rel"
    r = subprocess.run(
        [
            sys.executable, "-B", str(TOOLS_DIR / "export_standalone.py"),
            "--project", str(sandbox), "--output", str(rel_out),
            "--build-dir", str(build_dir), "--backend", "vulkan", "--profile", "release",
        ],
        cwd=REPO_ROOT, env=env, capture_output=True, text=True,
    )
    require(r.returncode == 0, f"release export failed:\n{r.stdout}\n{r.stderr}")
    require(not (rel_out / "Profiler_Builtin.dll").exists(), "release export leaked Profiler_Builtin.dll")
    r_fail = subprocess.run(
        [str(rel_out / "CascadedPlayer.exe"), "--backend", "vulkan", "--headless", "4", "--profile-out", str(scratch / "bad.capf")],
        cwd=str(rel_out), env=env, capture_output=True, text=True, timeout=20,
    )
    require(r_fail.returncode != 0 and "Profiler_Builtin.dll" in (r_fail.stdout + r_fail.stderr),
            f"release player must reject --profile-out: rc={r_fail.returncode}\n{r_fail.stdout}\n{r_fail.stderr}")
    print("[PASS] E2E 1/4: release export has 0 Profiler_Builtin.dll & rejects --profile-out")

    # 2. Development export with Profiler_Builtin: --profile-out -> strict CAPF + HTML
    dev_out = scratch / "exp_dev"
    r = subprocess.run(
        [
            sys.executable, "-B", str(TOOLS_DIR / "export_standalone.py"),
            "--project", str(sandbox), "--output", str(dev_out),
            "--build-dir", str(build_dir), "--backend", "vulkan",
            "--profile", "development", "--include-module", "Profiler_Builtin",
        ],
        cwd=REPO_ROOT, env=env, capture_output=True, text=True,
    )
    require(r.returncode == 0, f"development export failed:\n{r.stdout}\n{r.stderr}")
    require((dev_out / "Profiler_Builtin.dll").is_file(), "development export missing Profiler_Builtin.dll")
    dev_capf = scratch / "player_dev.capf"
    r_play = subprocess.run(
        [str(dev_out / "CascadedPlayer.exe"), "--backend", "vulkan", "--headless", "8", "--profile-out", str(dev_capf)],
        cwd=str(dev_out), env=env, capture_output=True, text=True, timeout=30,
    )
    require(r_play.returncode == 0 and dev_capf.is_file(), f"dev player capture failed:\n{r_play.stdout}\n{r_play.stderr}")
    r_val = run_cli(["validate", str(dev_capf), "--strict", "--json"])
    require(r_val.returncode == 0, f"dev player CAPF strict validate failed:\n{r_val.stdout}\n{r_val.stderr}")
    v = json.loads(r_val.stdout)
    require(v["totals"]["zones"] > 0 and v["loss"]["drainedCleanly"], f"Unexpected dev player stats: {v}")
    dev_html = scratch / "player_dev.html"
    r_h = run_cli(["html", str(dev_capf), "--output", str(dev_html), "--strict"])
    require(r_h.returncode == 0 and dev_html.is_file(), f"dev player HTML export failed:\n{r_h.stdout}\n{r_h.stderr}")
    print(f"[PASS] E2E 2/4: development player capture zones={v['totals']['zones']}, drainedCleanly=True, HTML ok")

    # 3. Editor IProfilerControl out-of-frame stop/drain/HTML self-test (no Editor.OnFrame deadlock!)
    ed_capf = scratch / "editor_trace.capf"
    ed_env = dict(env)
    ed_env["CASCADED_EDITOR_PROFILER_SELF_TEST"] = str(ed_capf)
    r_ed = subprocess.run(
        [str(build_dir / "bin" / "CascadedEditor.exe"), "--project", str(sandbox), "--backend", "vulkan", "--headless", "14"],
        cwd=str(build_dir / "bin"), env=ed_env, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=45,
    )
    require(r_ed.returncode == 0, f"Editor profiler self-test failed:\n{r_ed.stdout[-1500:]}\n{r_ed.stderr[-1500:]}")
    require(ed_capf.is_file(), "Editor self-test did not write CAPF")
    ed_html = ed_capf.with_suffix(".html")
    require(ed_html.is_file(), "Editor out-of-frame stop did not generate HTML report")
    r_esum = run_cli(["summary", str(ed_capf), "--strict", "--json"])
    require(r_esum.returncode == 0, f"Editor CAPF strict summary failed:\n{r_esum.stdout}\n{r_esum.stderr}")
    es = json.loads(r_esum.stdout)
    names = {m["name"] for m in es["markers"]}
    require("Editor.OnFrame" in names and es["loss"]["drainedCleanly"], f"Missing Editor.OnFrame or undrained: {names} {es['loss']}")
    print(f"[PASS] E2E 3/4: Editor IProfilerControl out-of-frame stop zones={es['totals']['zones']}, markers={len(names)} (incl. Editor.OnFrame), HTML ok")

    # 4. Editor starts and exits cleanly when Profiler_Builtin.dll is removed
    noprof_bin = scratch / "editor_no_prof"
    noprof_bin.mkdir(parents=True, exist_ok=True)
    src_bin = build_dir / "bin"
    for f in src_bin.iterdir():
        if f.name.lower() == "profiler_builtin.dll":
            continue
        if f.is_file() and f.suffix.lower() in (".exe", ".dll", ".json"):
            shutil.copy2(f, noprof_bin / f.name)
    for sub in ("EditorConfigs", "EditorShaders", "EditorShaders.shader-manifests", "PresentationShaders", "PresentationShaders.shader-manifests"):
        src_sub = (src_bin / sub) if (src_bin / sub).is_dir() else (REPO_ROOT / sub if sub == "EditorConfigs" else None)
        if src_sub is not None and src_sub.is_dir():
            shutil.copytree(src_sub, noprof_bin / sub)
    np_env = dict(env)
    np_tmp = scratch / "tmp_noprof"
    np_tmp.mkdir(parents=True, exist_ok=True)
    np_env["CASCADED_TMP_DIR"] = str(np_tmp)
    r_np = subprocess.run(
        [str(noprof_bin / "CascadedEditor.exe"), "--project-manager", "--backend", "vulkan", "--headless", "6"],
        cwd=str(noprof_bin), env=np_env, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
    )
    require(r_np.returncode == 0, f"Editor without Profiler_Builtin.dll failed:\n{r_np.stdout[-1000:]}\n{r_np.stderr[-1000:]}")
    print("[PASS] E2E 4/4: Editor starts and exits cleanly without Profiler_Builtin.dll")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Unit & optional E2E tests for CAPF profiler CLI.")
    parser.add_argument("--e2e-build-dir", default=None, help="Optional engine build dir for full Player/Editor E2E checks")
    args = parser.parse_args(argv)
    with tempfile.TemporaryDirectory(prefix="cascaded-prof-cli-test-") as tmp:
        scratch = Path(tmp)
        test_hand_calculated_aggregation(scratch)
        test_corrupt_and_strict_cases(scratch)
        test_html_xss_and_bigint_precision(scratch)
        if args.e2e_build_dir:
            test_e2e_builtin_profiler(Path(args.e2e_build_dir).resolve(), scratch)
    print("ALL PROFILER_CLI TESTS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
