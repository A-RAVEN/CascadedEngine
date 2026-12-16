from copy import deepcopy
import gzip
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from task_bench_report import InvalidSamples, summarize


def fixture(candidate=False, changes=(0, 2, -4, 6, 8)):
    processes = []
    for pair, change in enumerate(changes):
        order = "ba" if pair % 2 else "ab"
        for position, side in enumerate(order):
            offset = change if side == "b" else 0
            version = "b" if candidate and side == "b" else "a"
            rows = [
                {"case": "graph-light", "n": 4, "ns": ns + offset, "checksum": 7,
                 "workers": 4, "phase": "stable"}
                for ns in (100, 200, 300)
            ]
            processes.append(dict(mode="throughput", machine="test", seed=1, workers=4, capture="off",
                                  version=version * 40, binary=version * 64, pair=pair, side=side,
                                  order=position, config="Release", affinity="0xf", rows=rows))
    return processes


def write_samples(path, processes):
    with gzip.open(path, "wt", encoding="utf-8") as stream:
        for process in processes:
            stream.write(json.dumps(process) + "\n")


class ReportTests(unittest.TestCase):
    def setUp(self):
        self.directory = TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name)
        self.raw = self.path / "samples.jsonl.gz"
        self.noise = self.path / "baseline.json"

    def test_quantiles_and_nearest_rank_noise(self):
        write_samples(self.raw, fixture())
        result = summarize(self.raw)
        data = result["groups"][0]["metrics"]["wall_ns"]
        self.assertEqual(result["pair_count"], 5)
        self.assertEqual(result["comparison"], "same-version")
        self.assertEqual(data["a"], dict(count=15, p50=200, p95=300, p99=300))
        self.assertEqual(data["b"]["p50"], 202)
        self.assertEqual(data["change_pct"]["p50"], dict(median=1, noise_p95=4, direction_pairs=3, decision="noise"))
        self.assertEqual(data["change_pct"]["p95"]["decision"], "descriptive")
        self.assertEqual(result["groups"][0]["metrics"]["ns_per_item"]["a"]["p50"], 50)

    def test_candidate_threshold_and_guardrail(self):
        write_samples(self.raw, fixture())
        self.noise.write_text(json.dumps(summarize(self.raw)), encoding="utf-8")
        for changes, expected in [
            ((-21, 2, -20, -20, -22), "improvement"),
            ((-20, 20, -20, 20, -20), "inconclusive"),
            ((-8, -8, -8, -8, -8), "inconclusive"),
            ((20, 20, 20, 20, -2), "regression"),
        ]:
            with self.subTest(changes=changes):
                write_samples(self.raw, fixture(True, changes))
                result = summarize(self.raw, self.noise)
                self.assertEqual(result["groups"][0]["metrics"]["wall_ns"]["change_pct"]["p50"]["decision"], expected)
                self.assertEqual(summarize(self.raw)["groups"][0]["metrics"]["wall_ns"]["change_pct"]["p50"]["decision"],
                                 "insufficient")

    def test_reject_unmatched_runs(self):
        broken = [
            (lambda rows: rows.pop(), "missing process"),
            (lambda rows: rows.append(deepcopy(rows[0])), "duplicate process"),
            (lambda rows: rows[0]["rows"].pop(), "sample count differs"),
            (lambda rows: rows[0]["rows"][0].update(n=5), "workload differs"),
            (lambda rows: rows[0]["rows"][0].update(checksum=0), "checksum"),
            (lambda rows: rows[0]["rows"][0].update(workers=8), "row worker count"),
            (lambda rows: rows[0].update(capture="on"), "capture=off"),
            (lambda rows: rows[0].update(affinity="0x1"), "affinity differs"),
            (lambda rows: rows[0].update(order=1), "alternate"),
            (lambda rows: rows[0].update(binary="c" * 64), "mixes throughput binaries"),
            (lambda rows: rows.__delitem__(slice(-2, None)), "at least five"),
        ]
        for change, error in broken:
            with self.subTest(error=error):
                processes = fixture()
                change(processes)
                write_samples(self.raw, processes)
                with self.assertRaisesRegex(InvalidSamples, error):
                    summarize(self.raw)

    def test_reject_mismatched_noise(self):
        write_samples(self.raw, fixture())
        baseline = summarize(self.raw)
        write_samples(self.raw, fixture(True))
        baseline["conditions"]["seed"] = 2
        self.noise.write_text(json.dumps(baseline), encoding="utf-8")
        with self.assertRaisesRegex(InvalidSamples, "conditions differ"):
            summarize(self.raw, self.noise)
        baseline["conditions"]["seed"] = 1
        baseline["groups"][0]["samples_per_process"] = 100
        self.noise.write_text(json.dumps(baseline), encoding="utf-8")
        with self.assertRaisesRegex(InvalidSamples, "noise workload or sample count differs"):
            summarize(self.raw, self.noise)

    def test_latency_uses_enqueue_and_accepts_early_return(self):
        processes = fixture()
        for process in processes:
            process["mode"] = "latency"
            for index, row in enumerate(process["rows"], 1):
                row.update(n=1, ns=20, id=index, thread=0, enqueue_ns=20, start_ns=40, end_ns=60,
                           callback_end_ns=50, return_ns=70, create_ns=5, submit_ns=10, join_ns=80)
        write_samples(self.raw, processes)
        metrics = summarize(self.raw)["groups"][0]["metrics"]
        self.assertEqual(metrics["queue_ns"]["a"]["p50"], 20)
        self.assertEqual(metrics["execute_ns"]["a"]["p50"], 20)
        self.assertEqual(metrics["callback_ns"]["a"]["p50"], 10)
        self.assertEqual(metrics["return_after_end"]["a"]["p50"], 1)
        processes[0]["rows"][0]["ns"] = 10
        write_samples(self.raw, processes)
        with self.assertRaisesRegex(InvalidSamples, "invalid task timeline"):
            summarize(self.raw)

    def test_below_resolution_does_not_divide_by_zero(self):
        processes = fixture()
        for process in processes:
            for row in process["rows"]:
                row["ns"] = 0
        write_samples(self.raw, processes)
        metrics = summarize(self.raw)["groups"][0]["metrics"]
        self.assertEqual(metrics["items_per_second"]["a"]["count"], 0)
        self.assertIsNone(metrics["wall_ns"]["change_pct"]["p50"]["median"])

    def test_cli_escapes_notes_and_fails_without_output(self):
        command = [sys.executable, str(Path(__file__).with_name("task_bench_report.py")), str(self.path)]
        write_samples(self.raw, fixture()[:-1])
        failed = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(failed.returncode, 2)
        self.assertIn("missing process", failed.stderr)
        self.assertFalse((self.path / "report.html").exists())
        self.assertFalse((self.path / "summary.json").exists())
        write_samples(self.raw, fixture())
        (self.path / "notes.txt").write_text("<script>alert(1)</script>", encoding="utf-8")
        subprocess.run(command, check=True)
        html = (self.path / "report.html").read_text(encoding="utf-8")
        self.assertIn('&lt;script&gt;alert(1)&lt;/script&gt;', html)
        self.assertIn('<html lang="zh-Hans">', html)
        self.assertNotIn('<script>', html)


if __name__ == "__main__":
    unittest.main()
