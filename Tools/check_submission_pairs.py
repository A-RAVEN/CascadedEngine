"""Fail closed on broken controls and paired inference."""
import unittest
from benchmark_vulkan_pairs import paired, quantile, verify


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

    def test_quantiles(self):
        self.assertEqual(quantile(list(range(1, 1001)), 99), 990)
        with self.assertRaises(ValueError):
            paired([1, 2], [1])
        r = paired([100, 200] * 5, [50, 100] * 5)
        self.assertEqual(r['ci95_pct'], [-50, -50])


if __name__ == '__main__':
    unittest.main()
