"""Guard against common mistakes when aggregating local measurements."""
import re
import subprocess
import unittest
from tools import verify as v


class TestObservations(unittest.TestCase):
    def test_duplicate_refresh(self):
        records = v.load("refresh-final.csv")
        records[2] = records[0].copy()
        with self.assertRaisesRegex(ValueError, "duplicate"):
            v.refresh(records)

    def test_missing_client_work(self):
        records = v.load("refresh-final.csv")
        records[0]["all3_us"] = records[0]["refresh_us"]
        with self.assertRaisesRegex(ValueError, "clock"):
            v.refresh(records)

    def test_strict_max_error(self):
        records = v.load("refresh-stress.csv")
        records[0]["all3_max_error"] = "0.001"
        with self.assertRaisesRegex(ValueError, "error"):
            v.refresh(records, True)

    def test_nonfinite_output(self):
        rows = v.load("validation.csv")
        rows[0]["ln_err"] = "nan"
        with self.assertRaisesRegex(ValueError, "error"):
            v.validation(rows)

    def test_missing_plaintext_sample(self):
        with self.assertRaisesRegex(ValueError, "plaintext"):
            v.plaintext(v.load("plaintext.csv")[1:])

    def test_wrong_selection_count(self):
        rows = v.load("selector.csv")
        rows[0]["outputs"] = "4096"
        with self.assertRaisesRegex(ValueError, "selection"):
            v.selector(rows)

    def test_archived_selector_ratio_uses_nearest_rank(self):
        result = v.selector(v.load("selector.csv"))
        self.assertAlmostEqual(result["conservative_slowdown"], 61.856696, places=5)

    def test_chart_matches_measurements(self):
        from tools.chart import chart
        self.assertEqual(chart(), (v.ROOT / "docs/refresh.svg").read_text(encoding="utf-8"))

    def test_local_links(self):
        if (v.ROOT / ".git").exists():
            names = subprocess.check_output(
                ["git", "ls-files", "-z", "--", "*.md"], cwd=v.ROOT
            ).decode("utf-8").split("\0")
            paths = (v.ROOT / name for name in names if name)
        else:
            # Source archives have no Git index. Skip generated dependency trees.
            paths = (p for p in v.ROOT.rglob("*.md")
                     if not {"deps-build", "deps", "build", ".venv"}.intersection(
                         p.relative_to(v.ROOT).parts))
        for path in paths:
            for target in re.findall(r'\]\(([^)\s]+)\)', path.read_text(encoding="utf-8")):
                if target.startswith(("https://", "http://", "#", "mailto:")):
                    continue
                link = (path.parent / target.split("#")[0]).resolve()
                self.assertTrue(link.is_relative_to(v.ROOT) and link.exists(), (path, target))


if __name__ == "__main__":
    unittest.main()
