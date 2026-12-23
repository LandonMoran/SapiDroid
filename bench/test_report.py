"""Unit tests for bench/report.py: medians, digest consistency and kernel-set checks."""
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import report


def write(path, lines):
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


class ReportTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def path(self, name):
        return os.path.join(self.tmp.name, name)

    def test_median_and_consistent_digest(self):
        p = self.path("ours.tsv")
        write(p, ["k 1 10 ab", "k 3 10 ab", "k 2 10 ab"])  # ns/op: 1e8, 3e8, 2e8 -> 2e8
        data = report.load(p)
        self.assertAlmostEqual(data["k"][0], 2e8)
        self.assertEqual(data["k"][1], 0xAB)

    def test_inconsistent_digest_is_rejected(self):
        p = self.path("ours.tsv")
        write(p, ["k 1 10 ab", "k 1 10 cd"])
        with self.assertRaises(ValueError):
            report.load(p)

    def test_mismatched_kernel_sets_fail(self):
        ours, same, shipped = self.path("ours.tsv"), self.path("same.tsv"), self.path("shipped.tsv")
        write(ours, ["a 1 10 ab"])
        write(same, ["a 1 10 ab"])
        write(shipped, ["b 1 10 ab"])
        res = subprocess.run([sys.executable, os.path.join(HERE, "report.py"), ours, same, shipped],
                             capture_output=True, text=True)
        self.assertEqual(res.returncode, 1)
        self.assertIn("kernel set differs", res.stderr)

    def test_output_digest_mismatch_fails(self):
        ours, same, shipped = self.path("ours.tsv"), self.path("same.tsv"), self.path("shipped.tsv")
        write(ours, ["a 1 10 ab"])
        write(same, ["a 1 10 ab"])
        write(shipped, ["a 1 10 cd"])
        res = subprocess.run([sys.executable, os.path.join(HERE, "report.py"), ours, same, shipped],
                             capture_output=True, text=True)
        self.assertEqual(res.returncode, 1)
        self.assertIn("NO", res.stdout)


if __name__ == "__main__":
    unittest.main()
