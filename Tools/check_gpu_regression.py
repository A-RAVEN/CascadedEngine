"""Exercise the Windows regression supervisor using short-lived stand-in processes."""
import _winapi
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from run_gpu_regression import ROOT, check_report, execute


WINDOW_SCRIPT = """import ctypes, time
u = ctypes.windll.user32
u.CreateWindowExW.restype = ctypes.c_void_p
h = u.CreateWindowExW(0x08000000, 'STATIC', 'regression fixture', 0x80000000,
                      0, 0, 1, 1, None, None, None, None)
if not h:
    raise AssertionError("window creation failed")
u.ShowWindow(ctypes.c_void_p(h), 4)
u.DestroyWindow(ctypes.c_void_p(h))
"""


FLUSH_SCRIPT = """import os, sys
marker = b'\\x1e' + os.environ['CASCADED_REGRESSION_TOKEN'].encode() + b' '
out = sys.stdout.buffer
out.write(marker + b'TestSync\\n' + b'A'*100 + b'\\n' + marker + b'sync\\n')
out.flush()
if sys.stdin.buffer.read(1) != b'Y':
    raise AssertionError('missing log acknowledgement')
with open('test_output/TestSync.log','rb') as stream:
    if stream.read() != b'A'*100 + b'\\n':
        raise AssertionError('unexpected log contents')
sys.stderr.buffer.write(b'B'*100)
sys.stderr.buffer.flush()
"""


class RunnerTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=ROOT / "tmp")
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)

    def child(self, name, script, timeout=10, limit=1024, **kwargs):
        folder = self.path / name
        execute([sys.executable, "-c", script], folder, timeout, limit, **kwargs)
        return folder

    def test_report(self):
        p = self.path / "results.json"
        with self.assertRaises(ValueError):
            check_report(p)
        for value in ("", "[]", "null", '[{"name":"case","status":"fail","exit_code":1}]'):
            p.write_text(value, encoding="utf8")
            with self.assertRaises(ValueError):
                check_report(p)
        p.write_text(json.dumps([dict(name="case", status="pass", duration_ms=0, exit_code=0)]), encoding="utf8")
        self.assertEqual(check_report(p), 1)
        with self.assertRaisesRegex(ValueError, "missing"):
            check_report(p, ["case", "omitted"])
        passing = json.loads(p.read_text())
        p.write_text(json.dumps(passing * 2), encoding="utf8")
        with self.assertRaisesRegex(ValueError, "malformed"):
            check_report(p, ["case"])
        # A previous run's passing report is never reused, even on an identical invocation.
        with self.assertRaises(FileExistsError):
            execute([sys.executable, "-c", "pass"], self.path, 10, 1024)
        with self.assertRaisesRegex(RuntimeError, "exit 7"):
            self.child("exit", "raise SystemExit(7)")

    def test_window_watch(self):
        # A non-activating, immediately destroyed top-level window in a grandchild.
        popup = WINDOW_SCRIPT
        for event, script in (("show", popup), ("foreground", popup.replace(
                "u.ShowWindow(ctypes.c_void_p(h), 4)",
                "u.NotifyWinEvent(3, ctypes.c_void_p(h), 0, 0)"))):
            command = "import subprocess, sys; subprocess.run([sys.executable, '-c', " + repr(script) + "], check=True)"
            with self.assertRaisesRegex(RuntimeError, f"window-{event} pid=[0-9]+"):
                self.child(event, command, quiet=True)
        # A separate process emits the same event while the observed job is active.
        with subprocess.Popen([sys.executable, "-c", "import time; time.sleep(.3)\n" + popup],
                              creationflags=subprocess.CREATE_NO_WINDOW) as unrelated:
            self.child("unrelated", "import time; time.sleep(.9)", quiet=True)
            self.assertEqual(unrelated.wait(), 0)

    def test_budget(self):
        for kind in ("stdout", "stderr", "application", "validation"):
            with self.subTest(kind=kind):
                stream = {"stderr": "sys.stderr.buffer", "validation": "os.fdopen(msvcrt.open_osfhandle(int(os.environ['CASCADED_VALIDATION_HANDLE']), os.O_WRONLY), 'wb')"
                          }.get(kind, "sys.stdout.buffer")
                script = "import sys, os, msvcrt\ns=" + stream + "\n"
                if kind in ("application", "validation"):
                    script += "s.write(b'\\x1e'+os.environ['CASCADED_REGRESSION_TOKEN'].encode()+b' TestFixture\\n')\n"
                script += "s.write(b'x'*8192); s.flush()"
                with self.assertRaisesRegex(RuntimeError, "log-limit"):
                    self.child(kind, script, limit=128)
                files = list((self.path / kind).rglob("*.log"))
                self.assertEqual(sum(f.stat().st_size for f in files), 128)
                name = {"application": "TestFixture.log", "validation": "TestFixture_validation.log"}.get(kind, kind + ".log")
                self.assertEqual(next(f for f in files if f.name == name).stat().st_size, 128)

    def test_shared_budget_and_flush(self):
        def check_flush(name, script):
            with self.assertRaisesRegex(RuntimeError, "log-limit"):
                self.child(name, script, limit=128)
            self.assertEqual((self.path / name / "test_output/TestSync.log").read_bytes(), b"A"*100 + b"\n")
            self.assertEqual((self.path / name / "stderr.log").read_bytes(), b"B"*27, "missing post-ACK payload")

        check_flush("mixed", FLUSH_SCRIPT)
        # A child's traceback can exhaust exactly the same stderr allowance.
        bad = FLUSH_SCRIPT.replace("read(1) != b'Y'", "read(1) != b'N'")
        with self.assertRaisesRegex(AssertionError, "missing post-ACK payload"):
            check_flush("bad-ack", bad)
        self.assertTrue((self.path / "bad-ack/stderr.log").read_bytes().startswith(b"Traceback"))

    def test_timeout(self):
        sleeper = "import time; time.sleep(60)"
        with subprocess.Popen([sys.executable, "-c", sleeper]) as unrelated:
            try:
                script = ("import subprocess, sys, time, pathlib\n"
                          f"p=subprocess.Popen([sys.executable,'-c',{sleeper!r}]); "
                          "pathlib.Path('pid').write_text(str(p.pid)); time.sleep(60)")
                with self.assertRaisesRegex(RuntimeError, "timeout"):
                    self.child("timeout", script, timeout=2)
                pid = int((self.path / "timeout/pid").read_text())
                # A terminated process may already have released its PID.
                try:
                    handle = _winapi.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
                except OSError as exc:
                    self.assertEqual(exc.winerror, 87)  # no process with this PID
                else:
                    try:
                        self.assertEqual(_winapi.WaitForSingleObject(handle, 1000), 0)
                    finally:
                        _winapi.CloseHandle(handle)
                self.assertIsNone(unrelated.poll())
            finally:
                unrelated.terminate()


if __name__ == "__main__":
    unittest.main(verbosity=2)
