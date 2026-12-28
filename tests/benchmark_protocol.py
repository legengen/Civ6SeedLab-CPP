"""只查计时口径和失败分支，不对 CI 机器跑分设下限。"""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import benchmark_gpu as bench


class Protocol(unittest.TestCase):
    def test_pairs(self):
        order = []

        def sample(path, mode, params, work, env):
            order.append((path, mode, env['SEEDLAB_CUDA_CACHE_DIR']))
            return (10 if len(order) <= 3 else 1), b'seed\n123\n', dict(reported_hits=1)

        configs = dict(baseline='gpu', candidate='gpu')
        report = bench.benchmark(dict(map='lakes', count=100), dict(baseline='A', candidate='B'),
                                 configs, sample, 3, True, True)
        self.assertEqual(''.join(x[0] for x in order), 'AABABBAAB')
        self.assertEqual(order[0][1], 'cpu')
        self.assertEqual(len(set(x[2] for x in order)), 2)
        self.assertEqual(report['summary']['candidate']['median'], 100)
        self.assertEqual(report['speedup'], 1)

    def test_reject(self):
        modes = dict(baseline='gpu', candidate='gpu')
        for payload, count in ((b'a\n2\n', 1), (b'a\n1\n', 2), (b'a\n', 0)):
            def run(path, *args):
                if path == 'old':
                    return 1, b'a\n1\n', dict(reported_hits=1)
                return 1, payload, dict(reported_hits=count)
            with self.assertRaises(RuntimeError):
                bench.benchmark(dict(map='terra', count=100), dict(baseline='old', candidate='new'),
                                modes, run, 1, False, False)


if __name__ == '__main__':
    unittest.main()
