#!/usr/bin/env python3
"""Offline CAPF v1.0 profiler analyzer & self-contained HTML timeline generator (P4).

Pure Python standard library (zero third-party dependencies, zero network access).
Commands:
  validate <file.capf> [--strict] [--json]
  summary  <file.capf> [--strict] [--json]
  html     <file.capf> --output <report.html> [--strict]

Exit codes:
  0 = OK (or lossy when --strict is not set)
  2 = CLI usage error
  3 = --strict rejected a lossy or undrained capture
  4 = Corrupt / unsupported CAPF file
"""
from __future__ import annotations

import argparse
import html as html_lib
import json
import math
import struct
import sys
from collections import defaultdict
from pathlib import Path
from typing import Any

sys.dont_write_bytecode = True

EXIT_OK = 0
EXIT_USAGE = 2
EXIT_STRICT_LOSSY = 3
EXIT_CORRUPT = 4

CAPF_MAGIC = b"CAPF"
CAPF_SUPPORTED_MAJOR = 1

SEC_THREADS = 1
SEC_MARKERS = 2
SEC_ZONES = 3
SEC_MARKS = 4
SEC_COUNTERS = 5
SEC_ASYNC = 6
SEC_LOSS_AND_META = 7
SEC_GPU_EXECUTIONS = 8
SEC_GPU_PASSES = 9
SEC_GPU_CALIBRATIONS = 10
SEC_GPU_STATS = 11

GPU_STATUS_NAMES = {
    0: "Ok",
    1: "Unavailable",
    2: "Failed",
    3: "LateAfterSessionStop",
    4: "CrossSession",
    5: "DuplicateSubmission",
    6: "BudgetDropped",
}

GPU_QUEUE_NAMES = {
    0: "None",
    1: "Direct",
    2: "Compute",
    3: "Transfer",
}

GPU_PASS_TYPE_NAMES = {
    0: "Render",
    1: "Compute",
}

MAX_ALLOWED_CALIBRATION_DEVIATION_NS = 50_000_000  # 50 ms upper bound for trustworthy projection

REQUIRED_SECTIONS = (
    SEC_THREADS,
    SEC_MARKERS,
    SEC_ZONES,
    SEC_MARKS,
    SEC_COUNTERS,
    SEC_ASYNC,
    SEC_LOSS_AND_META,
)

ZONE_FLAG_INCOMPLETE_PARENT = 1 << 0
ASYNC_FLAG_COMPLETED = 1 << 0
INVALID_THREAD_INDEX = 0xFFFFFFFF


class CapfFormatError(ValueError):
    def __init__(self, code: str, message: str) -> None:
        super().__init__(f"{code}: {message}")
        self.code = code
        self.message = message


def _decode_utf8_strict(raw: bytes, label: str) -> str:
    try:
        return raw.decode("utf-8", errors="strict")
    except UnicodeDecodeError as exc:
        raise CapfFormatError("E_CAPF_BAD_UTF8", f"Invalid UTF-8 in {label}: {exc}") from exc


def parse_capf(path: Path) -> dict[str, Any]:
    """Strictly parse and validate a CAPF v1.x binary capture file."""
    if not path.is_file():
        raise CapfFormatError("E_CAPF_NOT_FOUND", f"Capture file not found: {path}")
    data = path.read_bytes()
    file_len = len(data)
    if file_len < 40:
        raise CapfFormatError("E_CAPF_TRUNCATED", f"File too small for CAPF header ({file_len} < 40 bytes)")

    magic, major, minor, flags, section_count, session_id, clock_origin_ns, clock_freq_hz = struct.unpack_from(
        "<4sHHIIQQQ", data, 0
    )
    if magic != CAPF_MAGIC:
        raise CapfFormatError("E_CAPF_BAD_MAGIC", f"Invalid magic {magic!r}, expected {CAPF_MAGIC!r}")
    if major != CAPF_SUPPORTED_MAJOR:
        raise CapfFormatError(
            "E_CAPF_UNSUPPORTED_MAJOR",
            f"Unsupported CAPF major version {major} (supported: {CAPF_SUPPORTED_MAJOR})",
        )
    if clock_freq_hz == 0:
        raise CapfFormatError("E_CAPF_INVALID_CLOCK", "clockFreqHz must be non-zero")

    dir_end = 40 + section_count * 32
    if section_count == 0 or dir_end > file_len:
        raise CapfFormatError(
            "E_CAPF_TRUNCATED",
            f"Section directory ({section_count} entries -> {dir_end}B) exceeds file size ({file_len}B)",
        )

    sections: dict[int, tuple[int, int, int, int]] = {}
    ranges: list[tuple[int, int, int]] = []
    for i in range(section_count):
        s_type, s_flags, s_off, s_len, s_count = struct.unpack_from("<IIQQQ", data, 40 + i * 32)
        if s_type in sections:
            raise CapfFormatError("E_CAPF_DUP_SECTION", f"Duplicate section type {s_type}")
        if s_off < dir_end or s_off + s_len > file_len:
            raise CapfFormatError(
                "E_CAPF_SECTION_BOUNDS",
                f"Section {s_type} range [{s_off}, {s_off + s_len}) outside file payload [{dir_end}, {file_len})",
            )
        sections[s_type] = (s_flags, s_off, s_len, s_count)
        if s_len > 0:
            ranges.append((s_off, s_off + s_len, s_type))

    ranges.sort()
    for idx in range(1, len(ranges)):
        prev_start, prev_end, prev_type = ranges[idx - 1]
        cur_start, _cur_end, cur_type = ranges[idx]
        if cur_start < prev_end:
            raise CapfFormatError(
                "E_CAPF_SECTION_OVERLAP",
                f"Sections {prev_type} ([{prev_start},{prev_end})) and {cur_type} (start {cur_start}) overlap",
            )

    for req_sec in REQUIRED_SECTIONS:
        if req_sec not in sections:
            raise CapfFormatError("E_CAPF_MISSING_SECTION", f"Missing required CAPF section {req_sec}")

    # 1. THREADS
    threads: dict[int, dict[str, Any]] = {}
    _sf, off, length, count = sections[SEC_THREADS]
    pos = off
    end = off + length
    for i in range(count):
        if pos + 16 > end:
            raise CapfFormatError("E_CAPF_TRUNCATED", f"THREADS record {i} header truncated")
        os_tid, t_idx, name_len = struct.unpack_from("<QII", data, pos)
        pos += 16
        if pos + name_len > end:
            raise CapfFormatError("E_CAPF_TRUNCATED", f"THREADS record {i} name truncated")
        name = _decode_utf8_strict(data[pos : pos + name_len], f"THREADS[{i}].name")
        pos += name_len
        if t_idx in threads:
            raise CapfFormatError("E_CAPF_DUP_THREAD", f"Duplicate threadIndex {t_idx}")
        threads[t_idx] = {"threadIndex": t_idx, "osThreadId": os_tid, "name": name or f"Thread-{os_tid}"}
    if pos != end:
        raise CapfFormatError("E_CAPF_SECTION_TRAILING", f"THREADS section has {end - pos} trailing bytes")

    # 2. MARKERS
    markers: dict[int, dict[str, Any]] = {}
    _sf, off, length, count = sections[SEC_MARKERS]
    pos = off
    end = off + length
    for i in range(count):
        if pos + 20 > end:
            raise CapfFormatError("E_CAPF_TRUNCATED", f"MARKERS record {i} header truncated")
        m_id, line, n_len, c_len, fn_len, fi_len = struct.unpack_from("<QIHHHH", data, pos)
        pos += 20
        total_str = n_len + c_len + fn_len + fi_len
        if pos + total_str > end:
            raise CapfFormatError("E_CAPF_TRUNCATED", f"MARKERS record {i} strings truncated")
        name = _decode_utf8_strict(data[pos : pos + n_len], f"MARKERS[{i}].name")
        pos += n_len
        category = _decode_utf8_strict(data[pos : pos + c_len], f"MARKERS[{i}].category")
        pos += c_len
        function = _decode_utf8_strict(data[pos : pos + fn_len], f"MARKERS[{i}].function")
        pos += fn_len
        file_name = _decode_utf8_strict(data[pos : pos + fi_len], f"MARKERS[{i}].file")
        pos += fi_len
        if m_id == 0 or m_id in markers:
            raise CapfFormatError("E_CAPF_INVALID_MARKER", f"Invalid or duplicate markerId {m_id}")
        markers[m_id] = {
            "markerId": m_id,
            "name": name,
            "category": category,
            "function": function,
            "file": file_name,
            "line": line,
        }
    if pos != end:
        raise CapfFormatError("E_CAPF_SECTION_TRAILING", f"MARKERS section has {end - pos} trailing bytes")

    # 3. ZONES
    zones: list[dict[str, Any]] = []
    zone_ids: set[int] = set()
    _sf, off, length, count = sections[SEC_ZONES]
    if length != count * 56:
        raise CapfFormatError("E_CAPF_RECORD_SIZE", f"ZONES byteLength {length} != count {count} * 56")
    for i in range(count):
        ev_id, parent_id, m_id, b_ns, e_ns, seq, t_idx, z_flags = struct.unpack_from("<QQQQQQII", data, off + i * 56)
        if ev_id == 0 or ev_id in zone_ids:
            raise CapfFormatError("E_CAPF_INVALID_EVENT_ID", f"Invalid or duplicate zone eventId {ev_id}")
        if t_idx not in threads:
            raise CapfFormatError("E_CAPF_DANGLING_REF", f"ZONES[{i}] references unknown threadIndex {t_idx}")
        if m_id not in markers:
            raise CapfFormatError("E_CAPF_DANGLING_REF", f"ZONES[{i}] references unknown markerId {m_id}")
        if e_ns < b_ns:
            raise CapfFormatError("E_CAPF_NEGATIVE_DURATION", f"ZONES[{i}] endNs {e_ns} < beginNs {b_ns}")
        zone_ids.add(ev_id)
        zones.append(
            {
                "eventId": ev_id,
                "parentEventId": parent_id,
                "markerId": m_id,
                "beginNs": b_ns,
                "endNs": e_ns,
                "seq": seq,
                "threadIndex": t_idx,
                "flags": z_flags,
            }
        )
    for i, z in enumerate(zones):
        pid = z["parentEventId"]
        if pid != 0 and pid not in zone_ids and not (z["flags"] & ZONE_FLAG_INCOMPLETE_PARENT):
            raise CapfFormatError(
                "E_CAPF_DANGLING_REF",
                f"ZONES[{i}] eventId={z['eventId']} references missing parentEventId={pid} without incomplete flag",
            )

    # 4. MARKS
    marks: list[dict[str, Any]] = []
    _sf, off, length, count = sections[SEC_MARKS]
    if length != count * 24:
        raise CapfFormatError("E_CAPF_RECORD_SIZE", f"MARKS byteLength {length} != count {count} * 24")
    for i in range(count):
        m_id, ts_ns, t_idx, m_flags = struct.unpack_from("<QQII", data, off + i * 24)
        if t_idx not in threads:
            raise CapfFormatError("E_CAPF_DANGLING_REF", f"MARKS[{i}] references unknown threadIndex {t_idx}")
        if m_id not in markers:
            raise CapfFormatError("E_CAPF_DANGLING_REF", f"MARKS[{i}] references unknown markerId {m_id}")
        marks.append({"markerId": m_id, "timestampNs": ts_ns, "threadIndex": t_idx, "flags": m_flags})

    # 5. COUNTERS
    counters: list[dict[str, Any]] = []
    _sf, off, length, count = sections[SEC_COUNTERS]
    if length != count * 32:
        raise CapfFormatError("E_CAPF_RECORD_SIZE", f"COUNTERS byteLength {length} != count {count} * 32")
    for i in range(count):
        m_id, ts_ns, value, t_idx, c_flags = struct.unpack_from("<QQdII", data, off + i * 32)
        if t_idx not in threads:
            raise CapfFormatError("E_CAPF_DANGLING_REF", f"COUNTERS[{i}] references unknown threadIndex {t_idx}")
        if m_id not in markers:
            raise CapfFormatError("E_CAPF_DANGLING_REF", f"COUNTERS[{i}] references unknown markerId {m_id}")
        if not math.isfinite(value):
            raise CapfFormatError("E_CAPF_INVALID_VALUE", f"COUNTERS[{i}] contains non-finite value {value}")
        counters.append(
            {"markerId": m_id, "timestampNs": ts_ns, "value": value, "threadIndex": t_idx, "flags": c_flags}
        )

    # 6. ASYNC
    async_events: list[dict[str, Any]] = []
    _sf, off, length, count = sections[SEC_ASYNC]
    if length != count * 48:
        raise CapfFormatError("E_CAPF_RECORD_SIZE", f"ASYNC byteLength {length} != count {count} * 48")
    for i in range(count):
        act_id, m_id, b_ns, e_ns, b_th, e_th, a_flags, _res = struct.unpack_from("<QQQQIIII", data, off + i * 48)
        if m_id not in markers:
            raise CapfFormatError("E_CAPF_DANGLING_REF", f"ASYNC[{i}] references unknown markerId {m_id}")
        if b_th != INVALID_THREAD_INDEX and b_th not in threads:
            raise CapfFormatError("E_CAPF_DANGLING_REF", f"ASYNC[{i}] references unknown beginThread {b_th}")
        if e_th != INVALID_THREAD_INDEX and e_th not in threads:
            raise CapfFormatError("E_CAPF_DANGLING_REF", f"ASYNC[{i}] references unknown endThread {e_th}")
        completed = bool(a_flags & ASYNC_FLAG_COMPLETED)
        if completed and e_ns < b_ns:
            raise CapfFormatError("E_CAPF_NEGATIVE_DURATION", f"ASYNC[{i}] endNs {e_ns} < beginNs {b_ns}")
        async_events.append(
            {
                "activityId": act_id,
                "markerId": m_id,
                "beginNs": b_ns,
                "endNs": e_ns if completed else None,
                "beginThread": None if b_th == INVALID_THREAD_INDEX else b_th,
                "endThread": None if e_th == INVALID_THREAD_INDEX else e_th,
                "completed": completed,
                "flags": a_flags,
            }
        )

    # 7. LOSS_AND_META
    _sf, off, length, count = sections[SEC_LOSS_AND_META]
    if count != 1 or length != 104:
        raise CapfFormatError(
            "E_CAPF_RECORD_SIZE",
            f"LOSS_AND_META expected count=1 and byteLength=104, got count={count}, byteLength={length}",
        )
    (
        cap_start_ns,
        cap_end_ns,
        budget_max_bytes,
        budget_max_threads,
        budget_max_stack,
        budget_max_markers,
        budget_max_async,
        used_bytes,
        drop_thread,
        drop_buffer,
        drop_stack,
        drop_marker,
        drop_async,
        drop_incomplete_parent,
        drained_cleanly,
        outstanding_at_stop,
    ) = struct.unpack_from("<QQQIIIIQQQQQQQII", data, off)

    if cap_end_ns < cap_start_ns:
        raise CapfFormatError("E_CAPF_NEGATIVE_DURATION", f"captureEndNs {cap_end_ns} < captureStartNs {cap_start_ns}")

    meta = {
        "captureStartNs": cap_start_ns,
        "captureEndNs": cap_end_ns,
        "budget": {
            "maxBytes": budget_max_bytes,
            "maxThreads": budget_max_threads,
            "maxStackDepth": budget_max_stack,
            "maxMarkers": budget_max_markers,
            "maxAsyncActivities": budget_max_async,
        },
        "usedBytes": used_bytes,
        "drops": {
            "threadBudget": drop_thread,
            "bufferFull": drop_buffer,
            "stackOverflow": drop_stack,
            "markerBudget": drop_marker,
            "asyncBudget": drop_async,
            "incompleteParent": drop_incomplete_parent,
        },
        "drainedCleanly": bool(drained_cleanly),
        "outstandingAtStop": outstanding_at_stop,
    }

    # Optional P5 GPU sections (CAPF v1.1; absent in v1.0 pure-CPU files).
    gpu_executions: list[dict[str, Any]] = []
    if SEC_GPU_EXECUTIONS in sections:
        _sf, off, length, count = sections[SEC_GPU_EXECUTIONS]
        pos = off
        end = off + length
        seen_keys: set[tuple[int, int, int, int]] = set()
        for i in range(count):
            if pos + 92 > end:
                raise CapfFormatError("E_CAPF_TRUNCATED", f"GPU_EXECUTIONS record {i} header truncated")
            (
                g_sid,
                g_corr,
                g_inst,
                g_sub,
                g_req,
                g_ret,
                g_wb,
                g_we,
                g_gen,
                g_status,
                g_tid,
                g_first_pass,
                g_pass_cnt,
                g_bname_len,
                g_detail_len,
            ) = struct.unpack_from("<8Q7I", data, pos)
            pos += 92
            if pos + g_bname_len + g_detail_len > end:
                raise CapfFormatError("E_CAPF_TRUNCATED", f"GPU_EXECUTIONS record {i} strings truncated")
            bname = _decode_utf8_strict(data[pos : pos + g_bname_len], f"GPU_EXECUTIONS[{i}].backendName")
            pos += g_bname_len
            detail = _decode_utf8_strict(data[pos : pos + g_detail_len], f"GPU_EXECUTIONS[{i}].statusDetail")
            pos += g_detail_len
            if g_ret < g_req or g_we < g_wb:
                raise CapfFormatError("E_CAPF_NEGATIVE_DURATION", f"GPU_EXECUTIONS[{i}] has inverted CPU timestamps")
            if g_sub != 0:
                comp_key = (g_sid, g_inst, g_gen, g_sub)
                if comp_key in seen_keys:
                    raise CapfFormatError("E_CAPF_DUP_GPU_SUBMISSION", f"Duplicate GPU execution key {comp_key}")
                seen_keys.add(comp_key)
            gpu_executions.append(
                {
                    "executionIndex": i,
                    "sessionId": g_sid,
                    "correlationId": g_corr,
                    "backendInstanceId": g_inst,
                    "backendGeneration": g_gen,
                    "submissionId": g_sub,
                    "cpuRequestNs": g_req,
                    "cpuSubmitReturnNs": g_ret,
                    "cpuWaitBeginNs": g_wb,
                    "cpuWaitEndNs": g_we,
                    "status": g_status,
                    "statusName": GPU_STATUS_NAMES.get(g_status, f"Unknown({g_status})"),
                    "threadOsId": g_tid,
                    "firstPassIndex": g_first_pass,
                    "passCount": g_pass_cnt,
                    "backendName": bname,
                    "statusDetail": detail,
                }
            )
        if pos != end:
            raise CapfFormatError("E_CAPF_SECTION_TRAILING", f"GPU_EXECUTIONS section has {end - pos} trailing bytes")

    gpu_passes: list[dict[str, Any]] = []
    if SEC_GPU_PASSES in sections:
        _sf, off, length, count = sections[SEC_GPU_PASSES]
        pos = off
        end = off + length
        for i in range(count):
            if pos + 40 > end:
                raise CapfFormatError("E_CAPF_TRUNCATED", f"GPU_PASSES record {i} header truncated")
            exec_idx, p_type, orig_idx, q_type, g_beg, g_end, n_len, _res = struct.unpack_from("<4I2Q2I", data, pos)
            pos += 40
            if pos + n_len > end:
                raise CapfFormatError("E_CAPF_TRUNCATED", f"GPU_PASSES record {i} name truncated")
            p_name = _decode_utf8_strict(data[pos : pos + n_len], f"GPU_PASSES[{i}].name")
            pos += n_len
            if exec_idx >= len(gpu_executions):
                raise CapfFormatError("E_CAPF_DANGLING_REF", f"GPU_PASSES[{i}] references unknown executionIndex {exec_idx}")
            if g_end < g_beg:
                raise CapfFormatError("E_CAPF_NEGATIVE_DURATION", f"GPU_PASSES[{i}] gpuEndNs {g_end} < gpuBeginNs {g_beg}")
            gpu_passes.append(
                {
                    "executionIndex": exec_idx,
                    "passType": p_type,
                    "passTypeName": GPU_PASS_TYPE_NAMES.get(p_type, f"Type({p_type})"),
                    "originalPassIndex": orig_idx,
                    "queueType": q_type,
                    "queueName": GPU_QUEUE_NAMES.get(q_type, f"Queue({q_type})"),
                    "gpuBeginNs": g_beg,
                    "gpuEndNs": g_end,
                    "name": p_name,
                }
            )
        if pos != end:
            raise CapfFormatError("E_CAPF_SECTION_TRAILING", f"GPU_PASSES section has {end - pos} trailing bytes")

    claimed_passes: dict[int, int] = defaultdict(int)
    for p in gpu_passes:
        claimed_passes[p["executionIndex"]] += 1

    for e in gpu_executions:
        ex_idx = e["executionIndex"]
        first_p = e["firstPassIndex"]
        p_cnt = e["passCount"]
        if first_p + p_cnt > len(gpu_passes):
            raise CapfFormatError(
                "E_CAPF_DANGLING_REF",
                f"GPU_EXECUTIONS[{ex_idx}] pass range exceeds GPU_PASSES ({len(gpu_passes)})",
            )
        for pi in range(first_p, first_p + p_cnt):
            if gpu_passes[pi]["executionIndex"] != ex_idx:
                raise CapfFormatError(
                    "E_CAPF_PASS_OWNERSHIP",
                    f"GPU_EXECUTIONS[{ex_idx}] slice contains GPU_PASSES[{pi}] owned by execution {gpu_passes[pi]['executionIndex']}",
                )
        if claimed_passes.get(ex_idx, 0) != p_cnt:
            raise CapfFormatError(
                "E_CAPF_PASS_OWNERSHIP",
                f"GPU_EXECUTIONS[{ex_idx}] passCount={p_cnt} != actual referenced passes {claimed_passes.get(ex_idx, 0)}",
            )

    gpu_calibrations: list[dict[str, Any]] = []
    if SEC_GPU_CALIBRATIONS in sections:
        _sf, off, length, count = sections[SEC_GPU_CALIBRATIONS]
        pos = off
        end = off + length
        for i in range(count):
            if pos + 76 > end:
                raise CapfFormatError("E_CAPF_TRUNCATED", f"GPU_CLOCK_CALIBRATIONS record {i} header truncated")
            (
                c_sid,
                c_inst,
                c_cpu,
                c_gpu,
                c_dev,
                c_rb,
                c_re,
                c_gen,
                c_q,
                c_valid,
                c_bname_len,
                c_reason_len,
            ) = struct.unpack_from("<7Q5I", data, pos)
            pos += 76
            if pos + c_bname_len + c_reason_len > end:
                raise CapfFormatError("E_CAPF_TRUNCATED", f"GPU_CLOCK_CALIBRATIONS record {i} strings truncated")
            bname = _decode_utf8_strict(data[pos : pos + c_bname_len], f"GPU_CLOCK_CALIBRATIONS[{i}].backendName")
            pos += c_bname_len
            reason = _decode_utf8_strict(data[pos : pos + c_reason_len], f"GPU_CLOCK_CALIBRATIONS[{i}].reason")
            pos += c_reason_len
            if c_valid and c_re < c_rb:
                raise CapfFormatError(
                    "E_CAPF_NEGATIVE_DURATION",
                    f"GPU_CLOCK_CALIBRATIONS[{i}] validRangeEndCpuNs {c_re} < validRangeBeginCpuNs {c_rb}",
                )
            gpu_calibrations.append(
                {
                    "sessionId": c_sid,
                    "backendInstanceId": c_inst,
                    "backendGeneration": c_gen,
                    "queueType": c_q,
                    "queueName": GPU_QUEUE_NAMES.get(c_q, f"Queue({c_q})"),
                    "valid": bool(c_valid),
                    "cpuTimestampNs": c_cpu,
                    "gpuTimestampNs": c_gpu,
                    "maxDeviationNs": c_dev,
                    "validRangeBeginCpuNs": c_rb,
                    "validRangeEndCpuNs": c_re,
                    "backendName": bname,
                    "unavailableReason": reason,
                }
            )
        if pos != end:
            raise CapfFormatError(
                "E_CAPF_SECTION_TRAILING", f"GPU_CLOCK_CALIBRATIONS section has {end - pos} trailing bytes"
            )

    gpu_stats: dict[str, int] | None = None
    if SEC_GPU_STATS in sections:
        _sf, off, length, count = sections[SEC_GPU_STATS]
        if count != 1 or length != 80:
            raise CapfFormatError(
                "E_CAPF_RECORD_SIZE",
                f"GPU_STATS expected count=1 and byteLength=80, got count={count}, byteLength={length}",
            )
        vals = struct.unpack_from("<10Q", data, off)
        gpu_stats = {
            "executionCount": vals[0],
            "passCount": vals[1],
            "calibrationCount": vals[2],
            "countOk": vals[3],
            "countUnavailable": vals[4],
            "countFailed": vals[5],
            "countLateAfterSessionStop": vals[6],
            "countCrossSession": vals[7],
            "countDuplicateSubmission": vals[8],
            "countBudgetDropped": vals[9],
        }

    return {
        "header": {
            "major": major,
            "minor": minor,
            "flags": flags,
            "sessionId": session_id,
            "clockOriginNs": clock_origin_ns,
            "clockFreqHz": clock_freq_hz,
            "sectionCount": section_count,
        },
        "threads": threads,
        "markers": markers,
        "zones": zones,
        "marks": marks,
        "counters": counters,
        "async": async_events,
        "meta": meta,
        "gpu": {
            "executions": gpu_executions,
            "passes": gpu_passes,
            "calibrations": gpu_calibrations,
            "stats": gpu_stats,
        },
    }


def _union_duration_ns(intervals: list[tuple[int, int]]) -> int:
    """Exact integer nanosecond length of the union of [start, end] intervals."""
    clean = [(s, e) for s, e in intervals if e > s]
    if not clean:
        return 0
    clean.sort()
    total = 0
    cur_s, cur_e = clean[0]
    for s, e in clean[1:]:
        if s <= cur_e:
            if e > cur_e:
                cur_e = e
        else:
            total += cur_e - cur_s
            cur_s, cur_e = s, e
    total += cur_e - cur_s
    return total


def _percentile_ns(sorted_values: list[int], pct: float) -> int | None:
    if not sorted_values:
        return None
    rank = max(1, min(len(sorted_values), math.ceil((pct / 100.0) * len(sorted_values))))
    return sorted_values[rank - 1]


def _ns_to_ms(ns: int | None) -> float | None:
    if ns is None:
        return None
    return round(ns / 1_000_000.0, 6)


def summarize_capf(doc: dict[str, Any], source_path: str = "") -> dict[str, Any]:
    """Reproducible aggregation over parsed CAPF data (shared by CLI summary and HTML)."""
    threads = doc["threads"]
    markers = doc["markers"]
    zones = doc["zones"]
    async_events = doc["async"]
    meta = doc["meta"]
    hdr = doc["header"]

    # Map direct synchronous children by parentEventId (async activities are NEVER subtracted).
    children_by_parent: dict[int, list[tuple[int, int]]] = defaultdict(list)
    for z in zones:
        pid = z["parentEventId"]
        if pid != 0:
            children_by_parent[pid].append((z["beginNs"], z["endNs"]))

    # Compute exact inclusive and self durations per zone.
    zone_enriched: list[dict[str, Any]] = []
    by_marker: dict[int, list[tuple[int, int, int, int]]] = defaultdict(list)  # (begin, end, incl, self)
    by_marker_thread: dict[tuple[int, int], list[tuple[int, int, int, int]]] = defaultdict(list)
    all_zone_intervals: list[tuple[int, int]] = []
    incomplete_zone_count = 0

    for z in zones:
        b_ns = z["beginNs"]
        e_ns = z["endNs"]
        incl_ns = e_ns - b_ns
        raw_children = children_by_parent.get(z["eventId"])
        if raw_children:
            clamped = []
            for cs, ce in raw_children:
                s = max(b_ns, cs)
                e = min(e_ns, ce)
                if e > s:
                    clamped.append((s, e))
            child_union_ns = _union_duration_ns(clamped)
        else:
            child_union_ns = 0
        self_ns = max(0, incl_ns - child_union_ns)
        if z["flags"] & ZONE_FLAG_INCOMPLETE_PARENT:
            incomplete_zone_count += 1
        all_zone_intervals.append((b_ns, e_ns))
        by_marker[z["markerId"]].append((b_ns, e_ns, incl_ns, self_ns))
        by_marker_thread[(z["markerId"], z["threadIndex"])].append((b_ns, e_ns, incl_ns, self_ns))
        zone_enriched.append({**z, "inclusiveNs": incl_ns, "selfNs": self_ns})

    def aggregate_group(rows: list[tuple[int, int, int, int]]) -> dict[str, Any]:
        incls = sorted(r[2] for r in rows)
        selfs = [r[3] for r in rows]
        intervals = [(r[0], r[1]) for r in rows]
        parallel_work_ns = sum(incls)
        self_total_ns = sum(selfs)
        wall_span_ns = _union_duration_ns(intervals)
        return {
            "count": len(rows),
            "inclusiveTotalNs": parallel_work_ns,
            "inclusiveTotalMs": _ns_to_ms(parallel_work_ns),
            "parallelWorkTotalNs": parallel_work_ns,
            "parallelWorkTotalMs": _ns_to_ms(parallel_work_ns),
            "wallClockSpanNs": wall_span_ns,
            "wallClockSpanMs": _ns_to_ms(wall_span_ns),
            "selfTotalNs": self_total_ns,
            "selfTotalMs": _ns_to_ms(self_total_ns),
            "minMs": _ns_to_ms(incls[0]),
            "maxMs": _ns_to_ms(incls[-1]),
            "meanMs": _ns_to_ms(parallel_work_ns // len(rows)),
            "p50Ms": _ns_to_ms(_percentile_ns(incls, 50.0)),
            "p95Ms": _ns_to_ms(_percentile_ns(incls, 95.0)),
            "p99Ms": _ns_to_ms(_percentile_ns(incls, 99.0)),
        }

    marker_summaries: list[dict[str, Any]] = []
    for m_id, rows in sorted(by_marker.items(), key=lambda kv: (-sum(r[2] for r in kv[1]), kv[0])):
        m = markers[m_id]
        marker_summaries.append(
            {
                "markerId": str(m_id),
                "name": m["name"],
                "category": m["category"],
                "function": m["function"],
                "file": m["file"],
                "line": m["line"],
                **aggregate_group(rows),
            }
        )

    marker_thread_summaries: list[dict[str, Any]] = []
    for (m_id, t_idx), rows in sorted(by_marker_thread.items(), key=lambda kv: (kv[0][1], -sum(r[2] for r in kv[1]), kv[0][0])):
        m = markers[m_id]
        t = threads[t_idx]
        marker_thread_summaries.append(
            {
                "markerId": str(m_id),
                "name": m["name"],
                "category": m["category"],
                "threadIndex": t_idx,
                "threadName": t["name"],
                **aggregate_group(rows),
            }
        )

    # Async activities (completely separate from synchronous self-time).
    async_by_marker: dict[int, list[dict[str, Any]]] = defaultdict(list)
    incomplete_async_count = 0
    for ev in async_events:
        async_by_marker[ev["markerId"]].append(ev)
        if not ev["completed"]:
            incomplete_async_count += 1

    async_summaries: list[dict[str, Any]] = []
    for m_id, evs in sorted(async_by_marker.items(), key=lambda kv: kv[0]):
        m = markers[m_id]
        completed_durs = sorted(ev["endNs"] - ev["beginNs"] for ev in evs if ev["completed"] and ev["endNs"] is not None)
        comp_intervals = [(ev["beginNs"], ev["endNs"]) for ev in evs if ev["completed"] and ev["endNs"] is not None]
        inc_cnt = len(evs) - len(completed_durs)
        total_ns = sum(completed_durs) if completed_durs else None
        wall_ns = _union_duration_ns(comp_intervals) if comp_intervals else None
        async_summaries.append(
            {
                "markerId": str(m_id),
                "name": m["name"],
                "category": m["category"],
                "count": len(evs),
                "completedCount": len(completed_durs),
                "incompleteCount": inc_cnt,
                "parallelWorkTotalNs": total_ns,
                "parallelWorkTotalMs": _ns_to_ms(total_ns),
                "wallClockSpanNs": wall_ns,
                "wallClockSpanMs": _ns_to_ms(wall_ns),
                "p50Ms": _ns_to_ms(_percentile_ns(completed_durs, 50.0)),
                "p95Ms": _ns_to_ms(_percentile_ns(completed_durs, 95.0)),
                "p99Ms": _ns_to_ms(_percentile_ns(completed_durs, 99.0)),
            }
        )

    drops = dict(meta["drops"])
    gpu_raw = doc.get("gpu") or {"executions": [], "passes": [], "calibrations": [], "stats": None}
    gpu_execs_raw = gpu_raw["executions"]
    gpu_passes_raw = gpu_raw["passes"]
    gpu_calibs_raw = gpu_raw["calibrations"]
    gpu_stats_raw = gpu_raw["stats"]

    # Index calibrations by (sessionId, backendInstanceId, backendGeneration, queueType).
    calibs_by_key: dict[tuple[int, int, int, int], list[dict[str, Any]]] = defaultdict(list)
    for c in gpu_calibs_raw:
        key = (c["sessionId"], c["backendInstanceId"], c["backendGeneration"], c["queueType"])
        calibs_by_key[key].append(c)

    def select_calibration(exec_rec: dict[str, Any], queue_type: int) -> tuple[dict[str, Any] | None, str]:
        key = (
            exec_rec["sessionId"],
            exec_rec["backendInstanceId"],
            exec_rec["backendGeneration"],
            queue_type,
        )
        cands = calibs_by_key.get(key)
        if not cands:
            return None, "no_calibration_sample"
        win_start = exec_rec["cpuRequestNs"]
        win_end = max(exec_rec["cpuSubmitReturnNs"], exec_rec["cpuWaitEndNs"])
        valid_cands = [c for c in cands if c["valid"]]
        if not valid_cands:
            return None, cands[0]["unavailableReason"] or "calibration_unavailable"
        covering = [
            c for c in valid_cands if c["validRangeBeginCpuNs"] <= win_start and win_end <= c["validRangeEndCpuNs"]
        ]
        if not covering:
            return None, "calibration_out_of_range"
        bounded = [c for c in covering if c["maxDeviationNs"] <= MAX_ALLOWED_CALIBRATION_DEVIATION_NS]
        if not bounded:
            return None, "calibration_deviation_exceeded"
        bounded.sort(key=lambda c: (c["maxDeviationNs"], abs(c["cpuTimestampNs"] - win_start)))
        return bounded[0], "calibrated"

    # Group passes by executionIndex and compute per-queue relative origin per (backend, gen, queue).
    passes_by_exec: dict[int, list[dict[str, Any]]] = defaultdict(list)
    queue_min_gpu_ns: dict[tuple[int, int, int], int] = {}
    for p in gpu_passes_raw:
        passes_by_exec[p["executionIndex"]].append(p)
        ex = gpu_execs_raw[p["executionIndex"]]
        qk = (ex["backendInstanceId"], ex["backendGeneration"], p["queueType"])
        cur_min = queue_min_gpu_ns.get(qk)
        if cur_min is None or p["gpuBeginNs"] < cur_min:
            queue_min_gpu_ns[qk] = p["gpuBeginNs"]

    gpu_execution_summaries: list[dict[str, Any]] = []
    for ex in gpu_execs_raw:
        ex_passes = passes_by_exec.get(ex["executionIndex"], [])
        per_queue_intervals: dict[int, list[tuple[int, int]]] = defaultdict(list)
        per_queue_work: dict[int, int] = defaultdict(int)
        per_queue_counts: dict[int, int] = defaultdict(int)
        projected_intervals_all: list[tuple[int, int]] = []
        all_passes_calibrated = bool(ex_passes)
        pass_out: list[dict[str, Any]] = []

        for p in ex_passes:
            dur_ns = p["gpuEndNs"] - p["gpuBeginNs"]
            qt = p["queueType"]
            per_queue_intervals[qt].append((p["gpuBeginNs"], p["gpuEndNs"]))
            per_queue_work[qt] += dur_ns
            per_queue_counts[qt] += 1
            qk = (ex["backendInstanceId"], ex["backendGeneration"], qt)
            local_off_ns = p["gpuBeginNs"] - queue_min_gpu_ns.get(qk, p["gpuBeginNs"])

            calib, align_reason = select_calibration(ex, qt)
            if calib is not None:
                proj_b = calib["cpuTimestampNs"] + (p["gpuBeginNs"] - calib["gpuTimestampNs"])
                proj_e = calib["cpuTimestampNs"] + (p["gpuEndNs"] - calib["gpuTimestampNs"])
                if proj_b < 0 or proj_e < 0:
                    all_passes_calibrated = False
                    align_reason = "calibration_domain_mismatch"
                    proj_b = None
                    proj_e = None
                    aligned = False
                    max_dev = None
                    cal_cpu = None
                    cal_gpu = None
                    cal_rb = None
                    cal_re = None
                else:
                    projected_intervals_all.append((proj_b, proj_e))
                    aligned = True
                    max_dev = calib["maxDeviationNs"]
                    cal_cpu = str(calib["cpuTimestampNs"])
                    cal_gpu = str(calib["gpuTimestampNs"])
                    cal_rb = str(calib["validRangeBeginCpuNs"])
                    cal_re = str(calib["validRangeEndCpuNs"])
            else:
                all_passes_calibrated = False
                proj_b = None
                proj_e = None
                aligned = False
                max_dev = None
                cal_cpu = None
                cal_gpu = None
                cal_rb = None
                cal_re = None

            pass_out.append(
                {
                    "passType": p["passTypeName"],
                    "originalPassIndex": p["originalPassIndex"],
                    "queue": p["queueName"],
                    "name": p["name"],
                    "gpuBeginNs": str(p["gpuBeginNs"]),
                    "gpuEndNs": str(p["gpuEndNs"]),
                    "gpuDurationNs": dur_ns,
                    "gpuDurationMs": _ns_to_ms(dur_ns),
                    "queueLocalOffsetNs": local_off_ns,
                    "alignedToCpu": aligned,
                    "alignmentStatus": align_reason,
                    "projectedCpuBeginNs": None if proj_b is None else str(proj_b),
                    "projectedCpuEndNs": None if proj_e is None else str(proj_e),
                    "maxDeviationNs": max_dev,
                    "calibrationCpuNs": cal_cpu,
                    "calibrationGpuNs": cal_gpu,
                    "calibrationValidRangeBeginCpuNs": cal_rb,
                    "calibrationValidRangeEndCpuNs": cal_re,
                }
            )

        queue_summaries: list[dict[str, Any]] = []
        parallel_work_ns = 0
        for qt in sorted(per_queue_intervals.keys()):
            q_work = per_queue_work[qt]
            q_span = _union_duration_ns(per_queue_intervals[qt])
            parallel_work_ns += q_work
            calib, align_reason = select_calibration(ex, qt)
            queue_summaries.append(
                {
                    "queue": GPU_QUEUE_NAMES.get(qt, f"Queue({qt})"),
                    "passCount": per_queue_counts[qt],
                    "gpuWorkTotalNs": q_work,
                    "gpuWorkTotalMs": _ns_to_ms(q_work),
                    "gpuQueueSpanNs": q_span,
                    "gpuQueueSpanMs": _ns_to_ms(q_span),
                    "calibrated": calib is not None,
                    "alignmentStatus": align_reason,
                    "maxDeviationNs": calib["maxDeviationNs"] if calib is not None else None,
                }
            )

        # Wall-clock GPU span across queues is ONLY valid when all passes are projected onto the common CPU clock.
        # Overlapping Direct & Compute intervals take their union, NEVER their sum!
        proj_wall_span_ns = _union_duration_ns(projected_intervals_all) if all_passes_calibrated else None
        submit_dur_ns = ex["cpuSubmitReturnNs"] - ex["cpuRequestNs"]
        wait_dur_ns = ex["cpuWaitEndNs"] - ex["cpuWaitBeginNs"]

        gpu_execution_summaries.append(
            {
                "executionIndex": ex["executionIndex"],
                "sessionId": str(ex["sessionId"]),
                "correlationId": str(ex["correlationId"]),
                "backendName": ex["backendName"],
                "backendInstanceId": str(ex["backendInstanceId"]),
                "backendGeneration": ex["backendGeneration"],
                "submissionId": str(ex["submissionId"]),
                "status": ex["statusName"],
                "statusDetail": ex["statusDetail"],
                "threadOsId": ex["threadOsId"],
                "cpuRequestNs": str(ex["cpuRequestNs"]),
                "cpuSubmitReturnNs": str(ex["cpuSubmitReturnNs"]),
                "cpuSubmitDurationMs": _ns_to_ms(submit_dur_ns),
                "cpuWaitBeginNs": str(ex["cpuWaitBeginNs"]),
                "cpuWaitEndNs": str(ex["cpuWaitEndNs"]),
                "cpuWaitDurationMs": _ns_to_ms(wait_dur_ns),
                "passCount": len(pass_out),
                "allPassesCalibrated": all_passes_calibrated,
                "gpuParallelWorkTotalNs": parallel_work_ns if pass_out else None,
                "gpuParallelWorkTotalMs": _ns_to_ms(parallel_work_ns) if pass_out else None,
                "gpuProjectedWallSpanNs": proj_wall_span_ns,
                "gpuProjectedWallSpanMs": _ns_to_ms(proj_wall_span_ns),
                "queues": queue_summaries,
                "passes": pass_out,
            }
        )

    gpu_budget_dropped = int((gpu_stats_raw or {}).get("countBudgetDropped", 0))
    if gpu_budget_dropped > 0:
        drops["gpuBudgetDropped"] = gpu_budget_dropped

    total_drops = sum(drops.values())
    drained_cleanly = bool(meta["drainedCleanly"])
    warnings: list[str] = []
    if not drained_cleanly:
        warnings.append(
            f"Capture did not drain cleanly (outstandingAtStop={meta['outstandingAtStop']}); results may be incomplete."
        )
    if total_drops > 0:
        nonzero = ", ".join(f"{k}={v}" for k, v in drops.items() if v > 0)
        warnings.append(f"Capture dropped {total_drops} event(s): {nonzero}.")
    if incomplete_zone_count > 0:
        warnings.append(f"{incomplete_zone_count} zone(s) have incomplete parent linkage.")
    if incomplete_async_count > 0:
        warnings.append(f"{incomplete_async_count} async activity record(s) did not complete before seal (not zero-filled).")
    if gpu_stats_raw:
        for field_key, label in (
            ("countUnavailable", "unavailable"),
            ("countFailed", "failed"),
            ("countLateAfterSessionStop", "late-after-stop"),
            ("countCrossSession", "cross-session"),
            ("countDuplicateSubmission", "duplicate-submission"),
        ):
            val = int(gpu_stats_raw.get(field_key, 0))
            if val > 0:
                warnings.append(f"GPU correlation recorded {val} {label} event(s).")

    lossy = bool((not drained_cleanly) or total_drops > 0 or incomplete_zone_count > 0 or incomplete_async_count > 0)

    total_parallel_work_ns = sum(z["inclusiveNs"] for z in zone_enriched)
    global_wall_span_ns = _union_duration_ns(all_zone_intervals)
    capture_window_ns = meta["captureEndNs"] - meta["captureStartNs"]

    result = {
        "schemaVersion": 1,
        "format": f"CAPF v{hdr['major']}.{hdr['minor']}",
        "units": "ms",
        "status": "lossy" if lossy else "ok",
        "source": source_path,
        "sessionId": str(hdr["sessionId"]),
        "clockOriginNs": str(hdr["clockOriginNs"]),
        "clockFreqHz": hdr["clockFreqHz"],
        "captureWindowNs": capture_window_ns,
        "captureWindowMs": _ns_to_ms(capture_window_ns),
        "totals": {
            "threads": len(threads),
            "markers": len(markers),
            "zones": len(zones),
            "marks": len(doc["marks"]),
            "counters": len(doc["counters"]),
            "asyncActivities": len(async_events),
            "gpuExecutions": len(gpu_execution_summaries),
            "gpuPasses": len(gpu_passes_raw),
            "gpuCalibrations": len(gpu_calibs_raw),
            "parallelWorkTotalNs": total_parallel_work_ns,
            "parallelWorkTotalMs": _ns_to_ms(total_parallel_work_ns),
            "wallClockSpanNs": global_wall_span_ns,
            "wallClockSpanMs": _ns_to_ms(global_wall_span_ns),
        },
        "loss": {
            "lossy": lossy,
            "drainedCleanly": drained_cleanly,
            "outstandingAtStop": meta["outstandingAtStop"],
            "usedBytes": meta["usedBytes"],
            "maxBytes": meta["budget"]["maxBytes"],
            "totalDrops": total_drops,
            "drops": drops,
            "incompleteZones": incomplete_zone_count,
            "incompleteAsync": incomplete_async_count,
        },
        "warnings": warnings,
        "markers": marker_summaries,
        "byMarkerThread": marker_thread_summaries,
        "asyncActivities": async_summaries,
        "gpu": {
            "stats": gpu_stats_raw,
            "calibrations": [
                {
                    "sessionId": str(c["sessionId"]),
                    "backendName": c["backendName"],
                    "backendInstanceId": str(c["backendInstanceId"]),
                    "backendGeneration": c["backendGeneration"],
                    "queue": c["queueName"],
                    "valid": c["valid"],
                    "cpuTimestampNs": str(c["cpuTimestampNs"]),
                    "gpuTimestampNs": str(c["gpuTimestampNs"]),
                    "maxDeviationNs": c["maxDeviationNs"],
                    "validRangeBeginCpuNs": str(c["validRangeBeginCpuNs"]),
                    "validRangeEndCpuNs": str(c["validRangeEndCpuNs"]),
                    "unavailableReason": c["unavailableReason"],
                }
                for c in gpu_calibs_raw
            ],
            "executions": gpu_execution_summaries,
        },
    }
    return result


def _safe_json_for_script(obj: Any) -> str:
    """Serialize JSON safely for inline <script> embedding (neutralizes </script>, <, >, &, line seps)."""
    raw = json.dumps(obj, ensure_ascii=False, separators=(",", ":"))
    return (
        raw.replace("&", "\\u0026")
        .replace("<", "\\u003c")
        .replace(">", "\\u003e")
        .replace("\u2028", "\\u2028")
        .replace("\u2029", "\\u2029")
    )


def render_html(doc: dict[str, Any], summary: dict[str, Any]) -> str:
    """Generate a single-file, zero-CDN, XSS-safe, BigInt-accurate offline HTML timeline."""
    threads_list = [
        {"threadIndex": t["threadIndex"], "osThreadId": str(t["osThreadId"]), "name": t["name"]}
        for _k, t in sorted(doc["threads"].items())
    ]
    markers_map = {
        str(m_id): {
            "name": m["name"],
            "category": m["category"],
            "function": m["function"],
            "line": m["line"],
        }
        for m_id, m in sorted(doc["markers"].items())
    }
    # Cap timeline payload to keep HTML responsive even on huge captures, while summary stays 100% exact.
    zones_payload = [
        {
            "id": str(z["eventId"]),
            "pid": str(z["parentEventId"]),
            "m": str(z["markerId"]),
            "t": z["threadIndex"],
            "b": str(z["beginNs"]),
            "e": str(z["endNs"]),
            "f": z["flags"],
        }
        for z in doc["zones"]
    ]
    marks_payload = [
        {"m": str(mk["markerId"]), "t": mk["threadIndex"], "ts": str(mk["timestampNs"])}
        for mk in doc["marks"]
    ]
    counters_payload = [
        {"m": str(c["markerId"]), "t": c["threadIndex"], "ts": str(c["timestampNs"]), "v": c["value"]}
        for c in doc["counters"]
    ]
    async_payload = [
        {
            "id": str(a["activityId"]),
            "m": str(a["markerId"]),
            "bt": a["beginThread"],
            "et": a["endThread"],
            "b": str(a["beginNs"]),
            "e": None if a["endNs"] is None else str(a["endNs"]),
            "ok": a["completed"],
        }
        for a in doc["async"]
    ]

    embedded = {
        "originNs": str(doc["header"]["clockOriginNs"]),
        "summary": summary,
        "threads": threads_list,
        "markers": markers_map,
        "zones": zones_payload,
        "marks": marks_payload,
        "counters": counters_payload,
        "async": async_payload,
    }
    payload_js = _safe_json_for_script(embedded)
    title = html_lib.escape(f"Cascaded Profiler Report - Session {summary['sessionId']}", quote=True)

    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{title}</title>
<style>
:root {{
  --bg: #11141a; --panel: #191e27; --border: #2a3241; --text: #e6edf3;
  --muted: #93a1b5; --accent: #58a6ff; --warn: #d29922; --err: #f85149; --ok: #3fb950;
}}
* {{ box-sizing: border-box; }}
body {{ margin: 0; font-family: system-ui, -apple-system, Segoe UI, sans-serif; background: var(--bg); color: var(--text); font-size: 13px; }}
header {{ padding: 12px 16px; background: var(--panel); border-bottom: 1px solid var(--border); display: flex; flex-wrap: wrap; gap: 12px; align-items: center; justify-content: space-between; }}
header h1 {{ margin: 0; font-size: 16px; font-weight: 600; }}
.meta-pills {{ display: flex; flex-wrap: wrap; gap: 8px; color: var(--muted); }}
.pill {{ padding: 2px 8px; border-radius: 4px; background: #222936; border: 1px solid var(--border); }}
.banner {{ display: none; padding: 10px 16px; background: #3b2610; border-bottom: 1px solid var(--warn); color: #ffd68a; font-weight: 500; }}
.banner.visible {{ display: block; }}
.controls {{ padding: 10px 16px; display: flex; flex-wrap: wrap; gap: 10px; align-items: center; background: #151922; border-bottom: 1px solid var(--border); }}
input, select, button {{ background: var(--panel); color: var(--text); border: 1px solid var(--border); border-radius: 4px; padding: 5px 8px; font-size: 12px; }}
button {{ cursor: pointer; }}
button:hover {{ border-color: var(--accent); }}
main {{ padding: 12px 16px; display: grid; grid-template-columns: 1fr; gap: 14px; }}
.card {{ background: var(--panel); border: 1px solid var(--border); border-radius: 6px; padding: 12px; }}
.card h2 {{ margin: 0 0 8px 0; font-size: 14px; color: #c9d4e3; }}
#timelineWrap {{ overflow-x: auto; border: 1px solid var(--border); border-radius: 4px; background: #0d1016; position: relative; }}
#timelineCanvas {{ display: block; width: 100%; height: 280px; cursor: grab; }}
#inspector {{ font-family: ui-monospace, Consolas, monospace; font-size: 12px; white-space: pre-wrap; color: #c9d4e3; margin-top: 8px; padding: 8px; background: #0f131a; border: 1px solid var(--border); border-radius: 4px; min-height: 54px; }}
table {{ width: 100%; border-collapse: collapse; font-size: 12px; }}
th, td {{ text-align: left; padding: 5px 8px; border-bottom: 1px solid var(--border); }}
th {{ color: var(--muted); position: sticky; top: 0; background: var(--panel); }}
td.num, th.num {{ text-align: right; font-variant-numeric: tabular-nums; }}
.scroll-table {{ max-height: 280px; overflow: auto; }}
#counterCanvas {{ width: 100%; height: 140px; background: #0d1016; border: 1px solid var(--border); border-radius: 4px; display: block; }}
</style>
</head>
<body>
<header>
  <h1>Cascaded Built-in Profiler</h1>
  <div class="meta-pills" id="metaPills"></div>
</header>
<div id="lossBanner" class="banner"></div>
<div class="controls">
  <label>Thread: <select id="threadFilter"><option value="all">All Threads</option></select></label>
  <label>Filter Name: <input id="nameFilter" type="text" placeholder="substring..."></label>
  <button id="zoomIn" type="button">Zoom +</button>
  <button id="zoomOut" type="button">Zoom -</button>
  <button id="zoomReset" type="button">Reset View</button>
  <span id="viewInfo" style="color:var(--muted)"></span>
</div>
<main>
  <section class="card">
    <h2>Timeline (BigInt Nanosecond Relative Offsets)</h2>
    <div id="timelineWrap"><canvas id="timelineCanvas"></canvas></div>
    <div id="inspector">Click any zone bar to inspect exact BigInt duration, inclusive/self time, and parent call stack.</div>
  </section>
  <section class="card">
    <h2>Marker Summary (ms)</h2>
    <div class="scroll-table">
      <table>
        <thead><tr>
          <th>Marker</th><th>Category</th><th class="num">Count</th>
          <th class="num">Parallel Work</th><th class="num">Wall Span</th><th class="num">Self Total</th>
          <th class="num">P50</th><th class="num">P95</th><th class="num">P99</th>
        </tr></thead>
        <tbody id="summaryBody"></tbody>
      </table>
    </div>
  </section>
  <section class="card">
    <h2>Async Activities</h2>
    <div class="scroll-table">
      <table>
        <thead><tr>
          <th>Marker</th><th class="num">Total</th><th class="num">Completed</th><th class="num">Incomplete</th>
          <th class="num">Parallel Work (ms)</th><th class="num">Wall Span (ms)</th><th class="num">P95 (ms)</th>
        </tr></thead>
        <tbody id="asyncBody"></tbody>
      </table>
    </div>
  </section>
  <section class="card" id="gpuCard" style="display:none">
    <h2>GPU Graph Timings &amp; Multi-Domain Calibration</h2>
    <div id="gpuCalibInfo" style="color:var(--muted); margin-bottom:8px; font-size:12px;"></div>
    <div class="scroll-table">
      <table>
        <thead><tr>
          <th>Backend / Key</th><th>Status</th><th class="num">Passes</th>
          <th class="num">CPU Submit (ms)</th><th class="num">CPU Wait (ms)</th>
          <th class="num">GPU Parallel Work (ms)</th><th class="num">GPU Calibrated Wall (ms)</th>
          <th>Calibration / Domain</th>
        </tr></thead>
        <tbody id="gpuBody"></tbody>
      </table>
    </div>
  </section>
  <section class="card">
    <h2>Counters</h2>
    <label>Series: <select id="counterSelect"></select></label>
    <canvas id="counterCanvas" width="800" height="140"></canvas>
  </section>
</main>
<script>
"use strict";
const DATA = {payload_js};

function nsDeltaMs(startStr, endStr) {{
  const diffNs = BigInt(endStr) - BigInt(startStr);
  return Number(diffNs) / 1e6;
}}

function relNs(tsStr, originBig) {{
  return BigInt(tsStr) - originBig;
}}

(function init() {{
  const summary = DATA.summary;
  const originBig = BigInt(DATA.originNs);
  const pills = document.getElementById("metaPills");
  const addPill = (txt) => {{
    const s = document.createElement("span");
    s.className = "pill";
    s.textContent = txt;
    pills.appendChild(s);
  }};
  addPill("Format: " + summary.format);
  addPill("Session: " + summary.sessionId);
  addPill("Zones: " + summary.totals.zones);
  addPill("Parallel Work: " + summary.totals.parallelWorkTotalMs.toFixed(3) + " ms");
  addPill("Wall Span: " + summary.totals.wallClockSpanMs.toFixed(3) + " ms");
  addPill("Status: " + summary.status);

  if (summary.loss && summary.loss.lossy) {{
    const banner = document.getElementById("lossBanner");
    banner.classList.add("visible");
    banner.textContent = "WARNING: " + (summary.warnings || []).join(" | ");
  }}

  const threadSelect = document.getElementById("threadFilter");
  const threadNames = new Map();
  for (const th of DATA.threads) {{
    threadNames.set(th.threadIndex, th.name);
    const opt = document.createElement("option");
    opt.value = String(th.threadIndex);
    opt.textContent = th.name + " (#" + th.threadIndex + ")";
    threadSelect.appendChild(opt);
  }}

  // Populate summary table strictly via textContent (XSS-safe).
  const sBody = document.getElementById("summaryBody");
  const fmt = (v) => (v === null || v === undefined) ? "-" : Number(v).toFixed(3);
  for (const row of summary.markers) {{
    const tr = document.createElement("tr");
    const vals = [row.name, row.category || "", String(row.count), fmt(row.parallelWorkTotalMs),
      fmt(row.wallClockSpanMs), fmt(row.selfTotalMs), fmt(row.p50Ms), fmt(row.p95Ms), fmt(row.p99Ms)];
    vals.forEach((txt, idx) => {{
      const td = document.createElement("td");
      if (idx >= 2) td.className = "num";
      td.textContent = txt;
      tr.appendChild(td);
    }});
    sBody.appendChild(tr);
  }}

  const aBody = document.getElementById("asyncBody");
  for (const row of summary.asyncActivities) {{
    const tr = document.createElement("tr");
    const vals = [row.name, String(row.count), String(row.completedCount), String(row.incompleteCount),
      fmt(row.parallelWorkTotalMs), fmt(row.wallClockSpanMs), fmt(row.p95Ms)];
    vals.forEach((txt, idx) => {{
      const td = document.createElement("td");
      if (idx >= 1) td.className = "num";
      td.textContent = txt;
      tr.appendChild(td);
    }});
    aBody.appendChild(tr);
  }}

  // Populate GPU Graph Timings card (multi-domain honest view; click row to inspect & link).
  const gpuInfo = summary.gpu || {{ executions: [], calibrations: [] }};
  if ((gpuInfo.executions && gpuInfo.executions.length > 0) || (gpuInfo.calibrations && gpuInfo.calibrations.length > 0)) {{
    document.getElementById("gpuCard").style.display = "block";
    const calibParts = (gpuInfo.calibrations || []).map((c) =>
      c.backendName + "/" + c.queue + ": " + (c.valid ? ("valid +/-" + (c.maxDeviationNs / 1e3).toFixed(1) + "us") : ("uncalibrated (" + (c.unavailableReason || "unsupported") + ")"))
    );
    document.getElementById("gpuCalibInfo").textContent = calibParts.length ? ("Clock Calibrations: " + calibParts.join(" | ")) : "Clock Calibrations: none";
    const gBody = document.getElementById("gpuBody");
    for (const ex of (gpuInfo.executions || [])) {{
      const tr = document.createElement("tr");
      tr.style.cursor = "pointer";
      const keyLabel = ex.backendName + " gen=" + ex.backendGeneration + " sub=" + ex.submissionId + " corr=" + ex.correlationId;
      const domainLabel = ex.allPassesCalibrated
        ? "calibrated (projected CPU timeline)"
        : ("uncalibrated per-queue tracks: " + (ex.queues || []).map((q) => q.queue + "=" + q.alignmentStatus).join(", "));
      const vals = [keyLabel, ex.status, String(ex.passCount), fmt(ex.cpuSubmitDurationMs), fmt(ex.cpuWaitDurationMs),
        fmt(ex.gpuParallelWorkTotalMs), fmt(ex.gpuProjectedWallSpanMs), domainLabel];
      vals.forEach((txt, idx) => {{
        const td = document.createElement("td");
        if (idx >= 2 && idx <= 6) td.className = "num";
        td.textContent = txt;
        tr.appendChild(td);
      }});
      tr.addEventListener("click", () => {{
        const passLines = (ex.passes || []).map((p) =>
          "  [" + p.queue + "] " + p.passType + "#" + p.originalPassIndex + " " + p.name +
          " gpu=" + fmt(p.gpuDurationMs) + "ms localOff=" + (p.queueLocalOffsetNs / 1e6).toFixed(3) + "ms " +
          (p.alignedToCpu ? ("cpuProj=[" + p.projectedCpuBeginNs + ".." + p.projectedCpuEndNs + "] +/-" + p.maxDeviationNs + "ns") : ("uncalibrated:" + p.alignmentStatus))
        );
        document.getElementById("inspector").textContent =
          "GPU Execution: " + keyLabel + " status=" + ex.status + (ex.statusDetail ? (" (" + ex.statusDetail + ")") : "") + "\\n" +
          "CPU Submit: [" + ex.cpuRequestNs + ".." + ex.cpuSubmitReturnNs + "] (" + fmt(ex.cpuSubmitDurationMs) + " ms) | " +
          "CPU Wait: [" + ex.cpuWaitBeginNs + ".." + ex.cpuWaitEndNs + "] (" + fmt(ex.cpuWaitDurationMs) + " ms)\\n" +
          "GPU Parallel Work: " + fmt(ex.gpuParallelWorkTotalMs) + " ms | GPU Calibrated Wall Span: " + fmt(ex.gpuProjectedWallSpanMs) + " ms\\n" +
          passLines.join("\\n");
      }});
      gBody.appendChild(tr);
    }}
  }}

  // Preprocess zones with exact BigInt relative offsets.
  let minRel = null, maxRel = null;
  const zoneById = new Map();
  const zones = DATA.zones.map((z) => {{
    const bRel = relNs(z.b, originBig);
    const eRel = relNs(z.e, originBig);
    const durNs = BigInt(z.e) - BigInt(z.b);
    if (minRel === null || bRel < minRel) minRel = bRel;
    if (maxRel === null || eRel > maxRel) maxRel = eRel;
    const mInfo = DATA.markers[z.m] || {{ name: "unknown", category: "" }};
    const item = {{
      id: z.id, pid: z.pid, t: z.t, name: mInfo.name, category: mInfo.category || "",
      bRel, eRel, durNs, durMs: Number(durNs) / 1e6, bStr: z.b, eStr: z.e, depth: 0
    }};
    zoneById.set(z.id, item);
    return item;
  }});
  for (const z of zones) {{
    let d = 0, cur = z.pid;
    while (cur && cur !== "0" && zoneById.has(cur) && d < 64) {{
      d++; cur = zoneById.get(cur).pid;
    }}
    z.depth = d;
  }}

  const totalSpanNs = (minRel !== null && maxRel !== null && maxRel > minRel) ? (maxRel - minRel) : 1000000n;
  const baseMinRel = minRel !== null ? minRel : 0n;
  let viewStart = 0.0;
  let viewSpan = Number(totalSpanNs);
  const canvas = document.getElementById("timelineCanvas");
  const ctx = canvas.getContext("2d");
  const inspector = document.getElementById("inspector");
  const nameFilter = document.getElementById("nameFilter");
  const viewInfo = document.getElementById("viewInfo");
  let drawnRects = [];

  function colorForName(name) {{
    let h = 2166136261;
    for (let i = 0; i < name.length; i++) h = Math.imul(h ^ name.charCodeAt(i), 16777619);
    const hue = Math.abs(h) % 360;
    return "hsl(" + hue + ", 55%, 42%)";
  }}

  function redraw() {{
    const dpr = window.devicePixelRatio || 1;
    const rect = canvas.getBoundingClientRect();
    const w = Math.max(300, Math.floor(rect.width));
    const h = 280;
    canvas.width = Math.floor(w * dpr);
    canvas.height = Math.floor(h * dpr);
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.fillStyle = "#0d1016";
    ctx.fillRect(0, 0, w, h);

    const tSel = threadSelect.value;
    const needle = nameFilter.value.trim().toLowerCase();
    const activeThreads = DATA.threads.filter((t) => tSel === "all" || String(t.threadIndex) === tSel);
    const laneHeight = Math.max(36, Math.floor((h - 24) / Math.max(1, activeThreads.length)));
    const threadRow = new Map();
    activeThreads.forEach((t, idx) => threadRow.set(t.threadIndex, idx));

    ctx.font = "11px ui-monospace, Consolas, monospace";
    drawnRects = [];
    for (const t of activeThreads) {{
      const y = 20 + threadRow.get(t.threadIndex) * laneHeight;
      ctx.strokeStyle = "#1f2633";
      ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(w, y); ctx.stroke();
      ctx.fillStyle = "#8b98ab";
      ctx.fillText(t.name, 6, y + 12);
    }}

    for (const z of zones) {{
      if (!threadRow.has(z.t)) continue;
      if (needle && z.name.toLowerCase().indexOf(needle) < 0) continue;
      const x0Ns = Number(z.bRel - baseMinRel);
      const x1Ns = Number(z.eRel - baseMinRel);
      const px0 = ((x0Ns - viewStart) / Math.max(1, viewSpan)) * w;
      const px1 = ((x1Ns - viewStart) / Math.max(1, viewSpan)) * w;
      if (px1 < 0 || px0 > w) continue;
      const barW = Math.max(2, px1 - px0);
      const baseY = 20 + threadRow.get(z.t) * laneHeight + 16;
      const barY = baseY + Math.min(z.depth, 4) * 14;
      const barH = 12;
      ctx.fillStyle = colorForName(z.name);
      ctx.fillRect(px0, barY, barW, barH);
      drawnRects.push({{ x: px0, y: barY, w: barW, h: barH, zone: z }});
      if (barW > 36) {{
        ctx.fillStyle = "#ffffff";
        ctx.fillText(z.name.slice(0, Math.floor(barW / 7)), px0 + 3, barY + 10);
      }}
    }}
    viewInfo.textContent = "Window: " + (viewSpan / 1e6).toFixed(3) + " ms";
  }}

  canvas.addEventListener("click", (ev) => {{
    const r = canvas.getBoundingClientRect();
    const mx = ev.clientX - r.left;
    const my = ev.clientY - r.top;
    for (let i = drawnRects.length - 1; i >= 0; i--) {{
      const box = drawnRects[i];
      if (mx >= box.x && mx <= box.x + box.w && my >= box.y && my <= box.y + box.h) {{
        const z = box.zone;
        const stack = [];
        let cur = z;
        while (cur && stack.length < 32) {{
          stack.push(cur.name + " (" + cur.durMs.toFixed(4) + " ms)");
          cur = (cur.pid && cur.pid !== "0") ? zoneById.get(cur.pid) : null;
        }}
        inspector.textContent =
          "Zone: " + z.name + " [" + (threadNames.get(z.t) || ("#" + z.t)) + "]\\n" +
          "Exact Duration: " + z.durNs.toString() + " ns (" + z.durMs.toFixed(6) + " ms)\\n" +
          "Raw Timestamps: begin=" + z.bStr + " end=" + z.eStr + "\\n" +
          "Call Stack: " + stack.reverse().join(" -> ");
        return;
      }}
    }}
  }});

  document.getElementById("zoomIn").addEventListener("click", () => {{
    const center = viewStart + viewSpan * 0.5;
    viewSpan = Math.max(1000, viewSpan * 0.5);
    viewStart = center - viewSpan * 0.5;
    redraw();
  }});
  document.getElementById("zoomOut").addEventListener("click", () => {{
    const center = viewStart + viewSpan * 0.5;
    viewSpan = Math.min(Number(totalSpanNs) * 2.0, viewSpan * 2.0);
    viewStart = center - viewSpan * 0.5;
    redraw();
  }});
  document.getElementById("zoomReset").addEventListener("click", () => {{
    viewStart = 0.0;
    viewSpan = Number(totalSpanNs);
    redraw();
  }});
  threadSelect.addEventListener("change", redraw);
  nameFilter.addEventListener("input", redraw);
  window.addEventListener("resize", redraw);

  // Counters sparkline
  const counterSelect = document.getElementById("counterSelect");
  const counterGroups = new Map();
  for (const c of DATA.counters) {{
    const mInfo = DATA.markers[c.m] || {{ name: "counter-" + c.m }};
    if (!counterGroups.has(c.m)) counterGroups.set(c.m, {{ name: mInfo.name, points: [] }});
    counterGroups.get(c.m).points.push({{ rel: Number(relNs(c.ts, originBig)), v: c.v }});
  }}
  for (const [mId, grp] of counterGroups.entries()) {{
    const opt = document.createElement("option");
    opt.value = mId;
    opt.textContent = grp.name + " (" + grp.points.length + " samples)";
    counterSelect.appendChild(opt);
  }}
  function drawCounter() {{
    const cv = document.getElementById("counterCanvas");
    const cctx = cv.getContext("2d");
    const cw = cv.width, ch = cv.height;
    cctx.fillStyle = "#0d1016";
    cctx.fillRect(0, 0, cw, ch);
    const grp = counterGroups.get(counterSelect.value);
    if (!grp || grp.points.length === 0) return;
    const pts = grp.points;
    const minT = pts[0].rel, maxT = Math.max(minT + 1, pts[pts.length - 1].rel);
    let minV = pts[0].v, maxV = pts[0].v;
    for (const p of pts) {{ if (p.v < minV) minV = p.v; if (p.v > maxV) maxV = p.v; }}
    if (maxV === minV) maxV = minV + 1;
    cctx.strokeStyle = "#58a6ff";
    cctx.lineWidth = 2;
    cctx.beginPath();
    pts.forEach((p, idx) => {{
      const x = 10 + ((p.rel - minT) / (maxT - minT)) * (cw - 20);
      const y = (ch - 12) - ((p.v - minV) / (maxV - minV)) * (ch - 26);
      if (idx === 0) cctx.moveTo(x, y);
      else cctx.lineTo(x, y);
    }});
    cctx.stroke();
  }}
  counterSelect.addEventListener("change", drawCounter);
  redraw();
  drawCounter();
}})();
</script>
</body>
</html>
"""


def main(argv: list[str] | None = None) -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")

    parser = argparse.ArgumentParser(description="Analyze CAPF profiler captures and render offline HTML.")
    sub = parser.add_subparsers(dest="command", required=True)

    p_val = sub.add_parser("validate", help="Strictly validate a CAPF capture file")
    p_val.add_argument("capture", type=Path)
    p_val.add_argument("--strict", action="store_true", help="Exit non-zero (3) on any drop or undrained session")
    p_val.add_argument("--json", action="store_true", help="Emit machine-readable JSON")

    p_sum = sub.add_parser("summary", help="Aggregate zone, self-time, parallel/wall, and async metrics")
    p_sum.add_argument("capture", type=Path)
    p_sum.add_argument("--strict", action="store_true", help="Exit non-zero (3) on any drop or undrained session")
    p_sum.add_argument("--json", action="store_true", help="Emit machine-readable JSON")

    p_html = sub.add_parser("html", help="Render a zero-CDN self-contained offline HTML timeline")
    p_html.add_argument("capture", type=Path)
    p_html.add_argument("--output", required=True, type=Path, help="Output HTML file path")
    p_html.add_argument("--strict", action="store_true", help="Exit non-zero (3) on any drop or undrained session")

    try:
        args = parser.parse_args(argv)
    except SystemExit as exc:
        return EXIT_USAGE if exc.code != 0 else EXIT_OK

    try:
        doc = parse_capf(args.capture)
    except CapfFormatError as exc:
        err_obj = {
            "schemaVersion": 1,
            "command": args.command,
            "status": "error",
            "code": exc.code,
            "error": exc.message,
        }
        if getattr(args, "json", False):
            print(json.dumps(err_obj, ensure_ascii=False, indent=2))
        else:
            print(f"ERROR: {exc}", file=sys.stderr)
        return EXIT_CORRUPT

    summary = summarize_capf(doc, source_path=str(args.capture))
    strict_failed = bool(args.strict and summary["loss"]["lossy"])

    if args.command == "validate":
        out_obj = {
            "schemaVersion": 1,
            "command": "validate",
            "status": "strict_rejected" if strict_failed else summary["status"],
            "format": summary["format"],
            "sessionId": summary["sessionId"],
            "totals": summary["totals"],
            "loss": summary["loss"],
            "warnings": summary["warnings"],
        }
        if args.json:
            print(json.dumps(out_obj, ensure_ascii=False, indent=2))
        else:
            print(
                f"CAPF {summary['format']} session={summary['sessionId']} status={out_obj['status']} "
                f"zones={summary['totals']['zones']} drops={summary['loss']['totalDrops']} "
                f"drained={summary['loss']['drainedCleanly']}"
            )
            for w in summary["warnings"]:
                print(f"WARNING: {w}", file=sys.stderr)
        return EXIT_STRICT_LOSSY if strict_failed else EXIT_OK

    if args.command == "summary":
        out_obj = {"command": "summary", **summary}
        if strict_failed:
            out_obj["status"] = "strict_rejected"
        if args.json:
            print(json.dumps(out_obj, ensure_ascii=False, indent=2))
        else:
            print(
                f"CAPF {summary['format']} session={summary['sessionId']} status={out_obj['status']} "
                f"parallelWork={summary['totals']['parallelWorkTotalMs']:.3f}ms "
                f"wallSpan={summary['totals']['wallClockSpanMs']:.3f}ms"
            )
            for m in summary["markers"][:15]:
                print(
                    f"  {m['name']}: n={m['count']} parallel={m['parallelWorkTotalMs']:.3f}ms "
                    f"wall={m['wallClockSpanMs']:.3f}ms self={m['selfTotalMs']:.3f}ms p95={m['p95Ms']:.3f}ms"
                )
            for w in summary["warnings"]:
                print(f"WARNING: {w}", file=sys.stderr)
        return EXIT_STRICT_LOSSY if strict_failed else EXIT_OK

    if args.command == "html":
        if strict_failed:
            for w in summary["warnings"]:
                print(f"STRICT ERROR: {w}", file=sys.stderr)
            return EXIT_STRICT_LOSSY
        html_text = render_html(doc, summary)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(html_text, encoding="utf-8")
        print(f"HTML OK: {args.output} ({len(html_text)} bytes, zones={summary['totals']['zones']})")
        return EXIT_OK

    return EXIT_USAGE


if __name__ == "__main__":
    raise SystemExit(main())
