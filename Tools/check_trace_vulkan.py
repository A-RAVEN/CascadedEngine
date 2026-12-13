"""Negative tests for CLI report validation, no NVIDIA tools required."""
from pathlib import Path
import sqlite3
import tempfile
import unittest

from trace_vulkan import graphics, timeline


class TraceChecks(unittest.TestCase):
    def test_gpu_metrics(self):
        with tempfile.TemporaryDirectory() as work:
            p = Path(work)
            with self.assertRaises(ValueError):
                graphics(p)
            (p / 'example.ngfx-gputrace').write_bytes(b'fixture')
            (p / 'BASE').mkdir()
            status = p / 'capture.log'
            status.write_text('Succeeded to export data:')
            metrics = p / 'BASE/GPUTRACE_FRAME.xls'
            metrics.write_text('sm__throughput\tnan\n')
            with self.assertRaises(ValueError):
                graphics(p)
            metrics.write_text('sm__throughput\t3.5\tna\t8\n')
            self.assertEqual(graphics(p)['metrics']['sm__throughput'], [3.5, None, 8.0])
            status.write_text('TARGET ERROR: GPU Performance Counters unavailable.')
            with self.assertRaises(ValueError):
                graphics(p)

    def test_correlated_buffers(self):
        db = sqlite3.connect(':memory:')
        self.addCleanup(db.close)
        db.executescript("""
            CREATE TABLE StringIds(id,value);
            INSERT INTO StringIds VALUES (1,'vkQueueSubmit'),(2,'vkWaitForFences'),(3,'main/pass');
            CREATE TABLE NVTX_EVENTS(start,end,globalTid,text,textId);
            CREATE TABLE VULKAN_API(start,end,globalTid,nameId,correlationId,endCorrelationId);
            CREATE TABLE VULKAN_WORKLOAD(start,end,correlationId,textId);
        """)
        for i in range(1000):
            t, k = i * 100, i * 3
            db.executemany('INSERT INTO NVTX_EVENTS VALUES(?,?,7,?,NULL)',
                           [(t, t + 99, 'steady'), (t, t + 95, 'main'), (t, t + 10, 'dispatch')])
            db.execute('INSERT INTO VULKAN_API VALUES(?,?,7,1,?,?)', (t, t+10, k, k+2))
            db.execute('INSERT INTO VULKAN_API VALUES(?,?,7,2,NULL,NULL)', (t+10, t+90))
            db.executemany('INSERT INTO VULKAN_WORKLOAD VALUES(?,?,?,?)',
                           [(t+10, t+30, k, None), (t+40, t+60, k+1, None), (t+60, t+70, k+2, None), (t+15, t+25, k, 3)])
        meta = dict(surface='offscreen', project='TwoPass2D', path='merged')
        with tempfile.TemporaryDirectory() as work:
            result = timeline(db, Path(work), meta)
            self.assertEqual(result['median']['gpuCommands'], 50)
            self.assertEqual(result['median']['gpuSpan'], 60)
            self.assertEqual(result['gpu_labels'], {'main/pass': 1000})
            db.execute('DELETE FROM VULKAN_API WHERE start=0')
            with self.assertRaisesRegex(ValueError, 'incomplete Vulkan'):
                timeline(db, Path(work), meta)

    def test_no_ticks(self):
        db = sqlite3.connect(':memory:')
        self.addCleanup(db.close)
        db.executescript('CREATE TABLE StringIds(id,value); CREATE TABLE NVTX_EVENTS(start,end,globalTid,text,textId);')
        with self.assertRaisesRegex(ValueError, 'disjoint NVTX ticks'):
            timeline(db, None, {})


if __name__ == '__main__':
    unittest.main()
