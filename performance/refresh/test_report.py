"""Regression checks for the offline report. Work only on a temporary copy."""
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import shutil
import unittest

from report import check, ROOT


class RejectBrokenCampaign(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        for name in ('tables', 'evidence'):
            shutil.copytree(ROOT/name, self.root/name)
        for name in ('driver6.cpp', 'breakdown.json'):
            shutil.copyfile(ROOT/name, self.root/name)
        self.evidence = self.root/'evidence'

    def test_missing_group(self):
        (self.evidence/'optionsrun.json').unlink()
        with self.assertRaisesRegex(ValueError, 'missing requested trial group'):
            check(self.root)

    def test_changed_log(self):
        f = self.evidence/'repeat_00_v7.log'
        f.write_bytes(f.read_bytes() + b'\n')
        with self.assertRaisesRegex(ValueError, 'SHA-256 mismatch'):
            check(self.root)

    def test_reordered_blocks(self):
        f = self.evidence/'repeat.json'
        obj = json.loads(f.read_text())
        obj['jobs'].reverse()
        f.write_text(json.dumps(obj))
        with self.assertRaisesRegex(ValueError, 'misordered'):
            check(self.root)

    def test_changed_output_table(self):
        f = self.root/'tables'/'summary.csv'
        f.write_bytes(f.read_bytes() + b'\n')
        with self.assertRaisesRegex(ValueError, 'summary table mismatch'):
            check(self.root)

    def test_swap_winner(self):
        (self.evidence/'pick.txt').write_text('v0\n')
        with self.assertRaisesRegex(ValueError, 'unexpected selection'):
            check(self.root)


if __name__=='__main__':
    unittest.main()
