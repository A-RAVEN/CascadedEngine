import unittest

from compare_execution_workloads import compare, schedule
from task_bench_report import InvalidSamples


class PairTests(unittest.TestCase):
    def setUp(self):
        self.group = dict(variants=["factory", "composition"], workers=2, cases=[["test", 2]])
        self.runs = [
            [v, pair, side, actual, [dict(case="test", variant=actual, workers=2, participants=2,
                                        n=2, checksum="123", checks=dict(commits=1),
                                        metrics=dict(total_ns=[1 if actual == "composition" else 2],
                                                     first_ns=[3], join_ns=[0]))]]
            for v, pair, side, actual in schedule(self.group)
        ]

    def test_only_stable_with_positive_base(self):
        result = {m: stat["change_pct"]["p50"]["decision"]
                  for _, _, m, _, _, stat in compare(self.group, self.runs)}
        self.assertEqual(result, dict(total_ns="improvement", first_ns="descriptive", join_ns="insufficient"))

    def test_mismatch(self):
        for change in (dict(checksum="0"), dict(workers=1), dict(n=3), dict(checks={}),
                       dict(variant="wrong"), dict(metrics=dict(total_ns=[float("nan")])),
                       dict(metrics=dict(total_ns=[1, 2]))):
            with self.subTest(change=change), self.assertRaises(InvalidSamples):
                self.runs[-1][4][0].update(change)
                list(compare(self.group, self.runs))
            self.setUp()

    def test_incomplete(self):
        with self.assertRaises(ValueError):
            list(compare(self.group, self.runs[:-1]))

    def test_noise(self):
        self.runs[1][4][0]["metrics"]["total_ns"] = [5]
        result = next(compare(self.group, self.runs))[-1]
        self.assertEqual(result["change_pct"]["p50"]["decision"], "inconclusive")


if __name__ == "__main__":
    unittest.main()
