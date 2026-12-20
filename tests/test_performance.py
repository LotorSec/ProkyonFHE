"""Exercise the opt-in result readers with the standard library in CI."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import unittest

PERF = Path(__file__).resolve().parents[1] / 'performance'


def run(script, *args):
    return subprocess.check_output([sys.executable, '-B', script, *args], cwd=PERF, text=True)


class TestPerformance(unittest.TestCase):
    def test_file_digests(self):
        files = set()
        for record in (PERF/'SHA256SUMS').read_text().splitlines():
            expected, name = record.split('  ', 1)
            path = (PERF/name).resolve()
            self.assertTrue(path.is_relative_to(PERF))
            self.assertNotIn(path, files)
            files.add(path)
            self.assertEqual(hashlib.sha256(path.read_bytes()).hexdigest(), expected, name)
        self.assertTrue(set(PERF.glob('cpu/*/*.tar.xz')).issubset(files))
        self.assertIn(PERF/'ProkyonFHE-Results.html', files)

    def test_activation_clocks(self):
        data = json.loads(run('gpu/verify_results.py'))
        self.assertEqual(data['candidate']['below_5ms'], 576)
        self.assertAlmostEqual(data['candidate']['median'], 4.410298, places=5)
        cycles = json.loads(run('gpu/verify_cycles.py'))
        total = cycles['extended']['dev-16']['total']
        self.assertEqual((total['n'], total['below50']), (256, 245))
        self.assertAlmostEqual(total['median'], 34.951, places=3)

    def test_full_complex_refresh(self):
        checked = run('refresh/report.py')
        self.assertIn('Under 5.895 ms 0 of 560', checked)
        self.assertEqual(checked.count('faster on 96/96'), 2)

    def test_dashboard_source(self):
        run('dashboard.py', '--check')

    def test_selection_reference(self):
        summary = json.loads((PERF/'cpu/results/results.json').read_text())['summary']
        candidate = summary['candidate']
        self.assertEqual(candidate['verified_outputs'], 412876800)
        ratio = candidate['latency_us'] / summary['clear_q25_us']
        self.assertAlmostEqual(ratio, 37.04, places=2)
        self.assertEqual(candidate['warm_above_10M'], 10)


if __name__ == '__main__':
    unittest.main()
