"""只查计时口径和失败分支，不对 CI 机器跑分设下限。"""
import json
from pathlib import Path
import sys
from unittest.mock import patch
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import benchmark_gpu as bench
import benchmark_report as audit


class Protocol(unittest.TestCase):
    def test_pairs(self):
        order = []

        def sample(path, mode, params, work, env):
            order.append((path, mode, env['SEEDLAB_CUDA_CACHE_DIR']))
            return (10 if len(order) <= 3 else 1), b'seed\n123\n', dict(reported_hits=1, scan_rate=len(order))

        configs = dict(baseline='gpu', candidate='gpu')
        report = bench.benchmark(dict(map='lakes', count=100), dict(baseline='A', candidate='B'),
                                 configs, sample, 3, True, True)
        self.assertEqual(''.join(x[0] for x in order), 'AABABBAAB')
        self.assertEqual(order[0][1], 'cpu')
        self.assertEqual(len(set(x[2] for x in order)), 2)
        self.assertEqual(report['summary']['candidate']['median'], 100)
        self.assertEqual(report['speedup'], 1)
        self.assertEqual(report['summary']['baseline']['first_seconds'], 10)
        self.assertEqual(report['summary']['candidate']['median_scan_rate'], 6)

    def test_windows_gate(self):
        self.assertFalse(bench.quiet([]))
        self.assertFalse(bench.quiet([dict(utilization_pct=None)]))
        self.assertFalse(bench.quiet([dict(utilization_pct=0), dict(utilization_pct=11)]))
        cases = {name: dict(gpu_before=[dict(utilization_pct=10)],
                            summary=dict(candidate=dict(median=goal, median_scan_rate=99999)))
                 for name, goal in bench.WINDOWS_TARGETS.items()}
        self.assertTrue(bench.windows_acceptance(cases)['passed'])
        cases['terra']['gpu_before'][0]['utilization_pct'] = 12
        self.assertFalse(bench.windows_acceptance(cases)['passed'])
        cases['terra']['gpu_before'][0]['utilization_pct'] = 0
        cases['lakes']['summary']['candidate']['median'] -= 0.001
        self.assertFalse(bench.windows_acceptance(cases)['passed'])

    def test_archived_suite(self):
        path = bench.REFERENCE.with_name('benchmark-windows-0def922.json')
        report = json.loads(path.read_text(encoding='utf-8'))
        table = audit.markdown(report)
        self.assertIn('231 条命中', table)
        self.assertIn('未启用 Windows 验收', table)
        self.assertIn('忙碌', table)
        report['acceptance'] = bench.windows_acceptance(report['cases'])
        self.assertIn('验收：未通过', audit.markdown(report))
        report['acceptance']['passed'] = True
        with self.assertRaisesRegex(ValueError, '验收'):
            audit.check_report(report)

    def test_reject_inconsistent_report(self):
        path = bench.REFERENCE.with_name('benchmark-windows-0def922.json')
        text = path.read_text(encoding='utf-8')
        for key, value in [('device', 'cpu'), ('round', 2), ('seconds', 1), ('reported_hits', 0)]:
            report = json.loads(text)
            report['cases']['lakes']['runs'][3][key] = value
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, 'lakes'):
                audit.check_report(report)
        report = json.loads(text)
        report['cases']['lakes']['summary']['candidate']['median'] += 1
        with self.assertRaisesRegex(ValueError, '汇总'):
            audit.check_report(report)

    def test_gpu_snapshot(self):
        with patch.object(bench.subprocess, 'run') as run:
            run.return_value.stdout = b'GPU, 591, 6141, 80, 43\nB, 591, 4096, [N/A], 0\n'
            a, b = bench.gpu_snapshot()
            self.assertEqual((a['temperature_c'], a['utilization_pct']), (80, 43))
            self.assertEqual((b['temperature_c'], b['utilization_pct']), (None, 0))
            run.side_effect = FileNotFoundError
            self.assertEqual(bench.gpu_snapshot(), [])

    def test_reference(self):
        sample = dict(params={'count': 32768}, hits=1, bytes=7, sha256='old')
        bench.check_reference('terra', sample, {'terra': sample})
        for change in [dict(hits=2), dict(bytes=8), dict(sha256='other'), dict(params={'count': 1})]:
            with self.assertRaises(RuntimeError):
                bench.check_reference('terra', dict(sample, **change), {'terra': sample})

    def test_statistics(self):
        rows = [dict(phase='measure', maps_per_second=x) for x in (2, 3, 4, 5, 500)]
        self.assertEqual(bench.summarize(rows), dict(median=4, mad=1, minimum=2, maximum=500))

    def test_backend_mismatch(self):
        for mode, log in [('cpu', 'CUDA: GPU'), ('gpu', '仅 CPU')]:
            with patch.object(bench.subprocess, 'run') as run:
                run.return_value.returncode = 0
                run.return_value.stderr = (log + '\n完成，扫描 1/1，命中 1，5 张/秒').encode()
                with self.assertRaisesRegex(RuntimeError, '后端'):
                    bench.cli('p', mode, dict(count=1), Path('.'), {})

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
