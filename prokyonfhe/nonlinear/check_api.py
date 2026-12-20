"""Exercise the native path, including partial batches and a full 32,768 rows."""
import json
from pathlib import Path
import unittest

import numpy as np

from . import evaluate
from .fixtures import make_fixture


class NativeTests(unittest.TestCase):
    def check_rows(self, rows):
        result = evaluate(rows)
        x = np.array(rows, dtype=np.float64)
        ex = np.exp(x)
        prob = ex / np.sum(ex, axis=1, keepdims=True)
        centered = x - np.mean(x, axis=1, keepdims=True)
        norm = centered / np.sqrt(np.var(x, axis=1, keepdims=True) + 1e-5)
        for key, expected in [("softmax", prob), ("layernorm", norm)]:
            self.assertEqual(np.shape(result[key]), x.shape)
            np.testing.assert_allclose(result[key], expected, atol=1e-6, rtol=0)
        self.assertLess(result["max_abs_error"], 1e-6)

    def test_single_row(self):
        self.check_rows([[-1, 0, 0, 1]])

    def test_example(self):
        self.check_rows(json.loads(Path(__file__).with_name("example.json").read_text()))

    def test_tile_boundary(self):
        self.check_rows(make_fixture(59103)[:8193])

    def test_full_batch(self):
        self.check_rows(make_fixture(59104))

    def test_reject_invalid(self):
        for rows in ([], [1, -1, 0, 0], [[0, 1]], [["0", "1", "-1", "0"]],
                     [[0, 0, 0, 0]], [[-1, -1, 1, 1.01]], [[np.nan, 0, 1, -1]],
                     np.zeros((32769, 4)), np.ones((1, 4), dtype=complex)):
            with self.subTest(shape=np.shape(rows)), self.assertRaises(ValueError):
                evaluate(rows)


if __name__ == "__main__":
    unittest.main()
