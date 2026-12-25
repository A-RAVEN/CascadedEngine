"""Deterministic CLI, timeline and recording lifecycle tests (no GPU required)."""
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import MagicMock, Mock, patch

from tracy_cli import analysis as a, capture, events

CLI = Path(__file__).with_name("profile.py").resolve()


def cli(*args, code=0):
    r = subprocess.run([sys.executable, "-B", CLI, *args, "--json"], capture_output=True, timeout=15)
    if r.returncode != code:
        raise AssertionError((r.returncode, r.stdout[-512:], r.stderr[-512:]))
    data = json.loads(r.stdout, parse_constant=lambda x: int(x))
    if not (data["schemaVersion"] == 1 and data["status"]):
        raise AssertionError('invalid Tracy CLI status or schema')
    return data


def summary(rows, **kwargs):
    lines = [events.HEADER+"\n"]
    for name, start, end, thread, source in rows:
        lines.append(f"{name}|{source}|3|{round(start*a.MS)}|{round((end-start)*a.MS)}|{thread}|\n")
    return a.summarize(*events.read_events(iter(lines)), **kwargs)


def timeline(stamps):
    return [(name, t, t+length, 1, "test.cpp") for t in stamps
            for name, length in [("Editor.RunFrame", .5), ("present", .25)]]


class Offline(unittest.TestCase):
    def test_entrypoints(self):
        for name in ("capture", "report", "spikes", "compare"):
            p = subprocess.run([sys.executable, "-B", CLI, name, "--help"], capture_output=True)
            self.assertEqual(p.returncode, 0)
        for args in (["capture", "--editor", "--duration", "0"], ["spikes", "x", "--threshold", "nan"],
                     ["compare", "a", "b", "--max-p95-increase-pct", "inf"], ["report", "x", "--warmup", "-1"]):
            cli(*args, code=2)
        with tempfile.TemporaryDirectory(prefix="测试 空格 ") as temp:
            trace = Path(temp)/"capture.tracy"
            trace.write_bytes(b"invalid")
            self.assertIn("csvexport", cli("report", trace, "--tools", temp, code=1)["error"])
            (trace.parent/"manifest.json").write_text('{"schemaVersion":1,"sha256":"bad"}')
            self.assertIn("SHA-256", cli("report", trace, code=1)["error"])
            (trace.parent/"manifest.json").write_text('{"number":1e999}')
            self.assertIn("invalid manifest", cli("report", trace, code=1)["error"])

    def test_bad_csv(self):
        for text in ("bad\n", events.HEADER+"\n", events.HEADER+"\na|b|0|1|2|3|",
                     events.HEADER+"\nname|file|1|-1|2|0|\n", events.HEADER+"\nfoo|bar\n"):
            with self.assertRaises(ValueError):
                events.read_events(io.StringIO(text))

    def test_zones(self):
        s = summary([("p", 0, 10, 1, "x"), ("p", 2, 8, 1, "y"),
                     ("g", 3, 5, 1, "z"), ("p", 1, 6, 2, "x")])
        self.assertEqual([r["self"] for r in s["zones"]], [4, 4, 2, 5])
        self.assertEqual(s["zones"][0]["p99"], 10)
        self.assertIsNone(s["intervals"]["all"]["mean"])
        for end in (3, 4):
            s = summary([("a", 0, 3, 1, "x"), ("b", end-3, end, 1, "x")])
            self.assertTrue(all(z["self"] is None for z in s["zones"]))

    def test_percentiles(self):
        s = summary(timeline([0, 1, 3, 7, 15]), warmup=1)
        self.assertEqual(s["intervals"]["all"]["n"], 4)
        post = s["intervals"]["afterWarmup"]
        self.assertEqual([post[k] for k in ["n", "p50", "p95", "p99"]], [3, 4, 7.6, 7.92])

    def test_stray_present_only_breaks_the_interrupted_pair(self):
        s = summary(timeline([0, 2, 4, 6])+[("present", 1, 1.2, 2, "other.cpp")],
                    warmup=0, threshold=0)
        self.assertEqual(s["frameErrors"], 1)
        self.assertEqual([(p["frame"], p["nextFrame"]) for p in s["spikes"]], [(2, 3), (3, 4)])

    def test_gaps(self):
        gap = summary([("Editor.RunFrame", 0, .5, 1, "test.cpp")] + timeline([1, 2, 3, 4]),
                      warmup=1, threshold=.5)
        self.assertEqual(gap["intervals"]["afterWarmup"]["n"], 2)
        self.assertEqual(gap["spikes"][0]["phase"], "warmup")
        self.assertEqual((gap["runFrame"]["first"], gap["runFrame"]["last"]), (.5, .5))
        for extra in ([], [("present", 2, 2.25, 1, "test.cpp")]*2):
            s = summary(timeline([0, 4, 6])+[("Editor.RunFrame", 2, 2.5, 1, "test.cpp")]+extra, warmup=0)
            self.assertEqual(s["frameErrors"], 1)
            self.assertEqual(s["intervals"]["all"]["n"], 1)

    def test_spikes(self):
        cross = summary([("Editor.RunFrame", 0, 2, 1, "c"), ("present", 1, 1.5, 2, "c"),
                         ("Editor.RunFrame", 3, 5, 1, "c"), ("present", 4, 4.5, 3, "c")], threshold=1)
        self.assertEqual([(z["thread"], z["presentThread"], z["nextPresentThread"])
                          for z in cross["spikes"]], [(1, 2, 3)])
        local = summary(timeline([0, 2, 4, 6]) + [("noise", 0, .5, 1, "test.cpp")], threshold=.5)
        self.assertEqual(local["spikes"][0]["ambiguous"], .25)
        self.assertEqual(local["spikes"][2]["ambiguous"], 0)
        rows = [("Editor.RunFrame", 0, 4, 1, "c"), ("present", 1, 2, 1, "c"),
                ("Editor.RunFrame", 6, 22, 1, "c"), ("present", 21, 21.5, 1, "c"),
                ("worker", 4, 14, 2, "c"), ("task", 5, 11, 2, "c")]
        spike, = summary(rows, threshold=16.67)["spikes"]
        self.assertEqual([spike[k] for k in ["previousTail", "betweenFrames", "nextHead"]], [3, 2, 15])
        self.assertEqual(sum(z["ms"] for z in spike["contributions"]), 18)
        self.assertEqual(spike["uncovered"], 2)
        self.assertEqual(spike["otherThreadOverlap"], [{"thread": 2, "ms": 10}])
        self.assertEqual(summary(rows, threshold=20)["spikes"], [])
        data = summary(timeline([0, 110, 240, 250]), warmup=2, threshold=100)
        self.assertEqual([s["duration"] for s in data["spikes"]], [130, 110])
        self.assertEqual(data["intervals"]["all"]["perMinute100"], 480)
        self.assertEqual(data["intervals"]["afterWarmup"]["over100"], 0)

    def test_budget(self):
        def sample(step):
            s = summary(timeline([i*step for i in range(101)]), warmup=0)
            meta = dict.fromkeys(a.CONDITIONS, "same")
            meta.update(healthy=True, readable=True, hostExit=0, captureExit=0, buildHash=str(step))
            s.update(manifest=meta, exporter="tool", sha256="abc", trace="trace")
            return s
        first, same, slower = sample(10), sample(10.5), sample(10.6)
        self.assertEqual(a.compare(first, same, 5)[0], 0)
        self.assertEqual(a.compare(first, slower, None)[0], 0)
        code, changes = a.compare(first, slower, 5)
        self.assertEqual(code, 3)
        self.assertAlmostEqual(changes["changes"]["afterWarmup"]["p95"]["pct"], 6)
        for key, value in (("backend", "different"), ("healthy", False), ("adapter", "unknown"),
                           ("readable", False), ("hostExit", 1), ("captureExit", 2), ("error", "fault")):
            row = dict(same, manifest={**same["manifest"], key: value})
            self.assertEqual(a.compare(first, row, 5)[0], 4)
        for row in [dict(first, manifest=None), dict(first, frameErrors=1)]:
            self.assertEqual(a.compare(row, same, 5)[0], 4)
        for field, value in [("n", 99), ("p95", 0)]:
            test = sample(10)
            test["intervals"]["afterWarmup"][field] = value
            self.assertEqual(a.compare(test, same, 5)[0], 4)

    def test_cli_budget_json(self):
        # Only substitute binary decoding. Invoke the actual entry point, manifest
        # checks, measurement, comparison and exit path in a separate interpreter.
        stub = """
import runpy, sys
sys.path.insert(0, sys.argv[1])
from tracy_cli import events
def fixture(path, tools):
    with path.open(encoding="utf8") as src:
        return events.read_events(src)
events.export = fixture
sys.argv = sys.argv[2:]
runpy.run_path(sys.argv[0], run_name="__main__")
"""
        with tempfile.TemporaryDirectory(prefix="轨迹 样本 ") as temp:
            folder = Path(temp)
            (folder/"tracy-csvexport.exe").touch()
            def sample(name, ns):
                path = folder/(name+".tracy")
                with path.open("w", encoding="utf8") as f:
                    print(events.HEADER, file=f)
                    for i in range(161):
                        print(f"Editor.RunFrame|source|1|{i*ns}|500000|1|", file=f)
                        print(f"present|source|2|{i*ns}|250000|1|", file=f)
                meta = dict.fromkeys(a.CONDITIONS, "same")
                meta.update(schemaVersion=1, sha256=events.digest(path), healthy=True,
                            readable=True, hostExit=0, captureExit=0)
                path.with_suffix(".manifest.json").write_text(json.dumps(meta))
                return path
            before = sample("基线", 10_000_000)
            for ns, code in [(10_500_000, 0), (10_600_000, 3)]:
                after = sample("变更", ns)
                r = subprocess.run([sys.executable, "-B", "-c", stub, CLI.parent, CLI, "compare", before,
                                    after, "--tools", folder, "--max-p95-increase-pct", "5", "--json"],
                                   capture_output=True, timeout=15)
                self.assertEqual(r.returncode, code, r.stderr)
                obj = json.loads(r.stdout, parse_constant=lambda text: int(text))
                self.assertEqual(obj["status"], "regression" if code else "ok")
                self.assertEqual(obj["changes"]["afterWarmup"]["p95"]["after"], ns/a.MS)


class Recording(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="采集 test ")
        self.addCleanup(temp.cleanup)
        self.path = Path(temp.name)
        self.host = Mock(pid=99)
        self.collector = Mock()
        self.host.poll.return_value = self.collector.poll.return_value = None
        self.win = MagicMock()
        self.win.owner.return_value = 99
        self.meta = {"duration": 1}
        self.now = 0
        self.log = capture.Log()
        self.log.feed(capture.READY + b" hwnd=0123\n")
        (self.path/"host.log").touch()
        (self.path/"capture.log").touch()

    def drive(self, advance=1):
        def pause(_):
            self.now += advance
        capture.supervise(self.win, self.host, self.collector, self.path, self.meta, self.log,
                          lambda: self.now, pause)

    def test_normal_close_and_output_isolation(self):
        def close(hwnd):
            self.assertEqual(hwnd, 0x123)
            self.log.feed(capture.CLOSED)
            self.host.poll.return_value = self.collector.poll.return_value = 0
        self.win.close_window.side_effect = close
        self.drive()
        self.assertEqual(self.meta["observedSeconds"], 1)
        with self.assertRaisesRegex(ValueError, "nonempty"):
            capture.reserve_folder(self.path)
        with patch.dict(os.environ, CASCADED_EDITOR_AGENT="1", TRACY_PORT="3"):
            env = capture.environment(1234)
            self.assertNotIn("CASCADED_EDITOR_AGENT", env)
            self.assertEqual(env["TRACY_PORT"], "1234")
            self.assertEqual(os.environ["TRACY_PORT"], "3")

    def test_foreign_port_and_window(self):
        self.win.listeners.return_value = [100]
        with self.assertRaisesRegex(RuntimeError, "another process"):
            capture.wait_listener(self.win, self.host, 8086)
        self.win.owner.return_value = 100
        with self.assertRaisesRegex(RuntimeError, "Refusing"):
            self.drive()
        self.win.close_window.assert_not_called()

    def test_timeout_disconnect_and_log_overflow(self):
        with self.assertRaisesRegex(RuntimeError, "Shutdown timed out"):
            self.drive(60)
        self.log = capture.Log()
        with self.assertRaisesRegex(RuntimeError, "readiness timed out"):
            self.drive(61)
        self.collector.poll.return_value = 0
        with self.assertRaisesRegex(RuntimeError, "Early exit"):
            self.drive()
        (self.path/"host.log").write_bytes(b"overflow")
        with patch.object(capture, "LOG_LIMIT", 1), self.assertRaisesRegex(RuntimeError, "log limit"):
            self.drive()

    def test_interrupt(self):
        with patch.object(capture, "wait_listener", side_effect=KeyboardInterrupt), self.assertRaises(KeyboardInterrupt):
            capture.record(self.win, "host", "tool", self.path, {"backend":"vulkan"}, self.log)
        self.win.Job.return_value.__exit__.assert_called_once()

    def test_assertion_even_after_success(self):
        self.log.feed(b"ThreadSafe Pointer Pool Is Not Rele")
        self.log.feed(b"ased Before Destruct")
        (self.path/"capture.log").write_bytes(b"done! Trace size")
        (self.path/"capture.tracy").write_bytes(b"fixture")
        self.meta.update(healthy=False, hostExit=0, captureExit=0)
        rows = ([("Editor.RunFrame", "", 1), ("present", "", 2)],
                {1: [(0, -1, 0), (0, -1, 1), (2_000_000_000, -2_000_000_001, 0),
                     (2_000_000_000, -2_000_000_001, 1)]})
        with patch.object(capture, "export", return_value=rows), self.assertRaisesRegex(RuntimeError, "host.log"):
            capture.verify(self.path, self.path, self.meta, self.log)
        self.assertTrue(self.meta["readable"])
        self.assertFalse(self.meta["healthy"])

    @unittest.skipUnless(os.name == "nt", "Windows Job ownership")
    def test_interrupted_assignment(self):
        from tracy_cli import windows
        import _winapi
        def interrupt(job, process):
            current = _winapi.GetCurrentProcess()
            self.observer = _winapi.DuplicateHandle(current, process, current, 0x00100000, False, 0)
            self.addCleanup(_winapi.CloseHandle, self.observer)
            raise KeyboardInterrupt()
        with windows.Job() as job, patch.object(windows, "assign_job", side_effect=interrupt):
            with self.assertRaises(KeyboardInterrupt):
                job.start([sys.executable, "-B", "-c", "pass"], capture.environment(1), self.path, self.path/"log")
        self.assertEqual(_winapi.WaitForSingleObject(self.observer, 2000), 0)

    @unittest.skipUnless(os.name == "nt", "Windows Job ownership")
    def test_job_does_not_kill_unrelated_process(self):
        from tracy_cli import windows
        import _winapi
        cmd = [sys.executable, "-B", "-c", "import time;time.sleep(30)"]
        with subprocess.Popen(cmd) as outside:
            try:
                with self.assertRaises(KeyboardInterrupt):
                    with windows.Job() as job:
                        child = job.start(cmd, capture.environment(1234), self.path, self.path/"child.log")
                        self.assertIsNone(child.poll())
                        observer = _winapi.OpenProcess(0x00100000, False, child.pid)
                        self.addCleanup(_winapi.CloseHandle, observer)
                        raise KeyboardInterrupt()
                self.assertIsNone(outside.poll())
                self.assertEqual(_winapi.WaitForSingleObject(observer, 2000), 0)
            finally:
                outside.kill()


if __name__ == "__main__":
    unittest.main()
