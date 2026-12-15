"""Fail closed on broken controls and paired inference."""
import unittest
from benchmark_vulkan_pairs import paired, quantile, verify
from diagnose_vulkan_submission import check_block, order, plan


class PairTest(unittest.TestCase):
    def test_path_and_output(self):
        a = dict(pixels='x', resize='240x240', idle=2, path='batch', submits=4)
        b = dict(a, path='merged', submits=2)
        verify([a, b], 'Mesh3D', 'window')
        for wrong in (dict(b, submits=4), dict(b, pixels='y'), dict(b, idle=1), dict(b, resize='')):
            with self.assertRaises(ValueError):
                verify([a, wrong], 'Mesh3D', 'window')

    def test_same_single_batch(self):
        a = dict(pixels='x', resize='240x240', idle=1, path='batch', submits=1)
        verify([a, dict(a, path='merged')], 'Mesh3D', 'offscreen')

    def test_interleave(self):
        for trial in range(2):
            ticks = plan(trial)
            self.assertEqual(ticks.count('blockAudit'), 80)
            for kind in ('batchTick', 'mergedTick'):
                self.assertEqual(ticks.count(kind), 1000)
        self.assertEqual(order(0)[:4], ['batch', 'merged', 'merged', 'batch'])
        self.assertEqual(order(1)[:4], ['merged', 'batch', 'batch', 'merged'])
        check_block('window', 1, 0, 'merged', (2, 2, 1, 2))
        check_block('window', 1, 0, 'merged', (2, 0, 1, 2), deferred=2)
        check_block('window', 0, 0, 'batch', (4, 3, 1, 2), deferred=1)
        with self.assertRaises(ValueError):
            check_block('window', 1, 0, 'merged', (2, 1, 1, 2), deferred=2)
        check_block('offscreen', 1, 1, 'batch', (1, 1, 0, 1))
        with self.assertRaises(ValueError):
            check_block('window', 0, 1, 'batch', (4, 4, 1, 2))
        with self.assertRaises(ValueError):
            check_block('window', 1, 0, 'merged', (2, 4, 1, 2))

    def test_quantiles(self):
        self.assertEqual(quantile(list(range(1, 1001)), 99), 990)
        with self.assertRaises(ValueError):
            paired([1, 2], [1])
        r = paired([100, 200] * 5, [50, 100] * 5)
        self.assertEqual(r['ci95_pct'], [-50, -50])


if __name__ == '__main__':
    unittest.main()
