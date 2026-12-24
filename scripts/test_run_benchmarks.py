"""Tests for run_benchmarks.py. Run with: python -m unittest discover -s scripts"""

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

import run_benchmarks

MACHINE = {
    "Generated (UTC)": "2026-01-02T03:04:05Z",
    "CPU": '"Test CPU, 2 GHz"',
    "Logical cores": "4",
    "RAM (GB)": "8.0",
    "System": "Linux x64",
    "Compiler": "g++ 13.3",
    "Build": "Release",
    "Payments per batch": "10000",
}
SPEEDS = (50000, 10000, 40000, 20000, 30000)


def report(speeds=SPEEDS, seconds=2.0, memory="50.0", **machine):
    details = {**MACHINE, **{key.replace("_", " "): value for key, value in machine.items()}}
    lines = ["OmniPay benchmark report"] + [f"{key},{value}" for key, value in details.items()] + ["", ",".join(run_benchmarks.RUN_FIELDS)]
    for run, speed in enumerate(speeds, start=1):
        lines.append(f"2,{run},1000,990,{seconds},{speed},10,20,{run * 100},9000,{memory}")
    return "\n".join(lines) + "\n"


class RunBenchmarksTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.readme = self.root / "README.md"
        self.readme.write_text(
            f"# Title\n\nBefore\n\n{run_benchmarks.START}\nold\n{run_benchmarks.END}\n\nAfter\n", encoding="utf-8"
        )

    def run_script(self, *arguments):
        """Return (exit code, everything printed)."""
        output = io.StringIO()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            code = run_benchmarks.main(["--root", str(self.root), *arguments])
        return code, output.getvalue()

    def show(self, text, *options):
        path = self.root / "report.csv"
        path.write_text(text, encoding="utf-8")
        return self.run_script(str(path), *options)

    def test_shows_median_and_spread(self):
        code, output = self.show(report())
        self.assertEqual(code, 0)
        self.assertIn("| 2 | **30,000** | 10,000 to 50,000 | 10 µs | 20 µs | 300 µs | 100 to 500 µs | 50 MB |", output)

    def test_shows_the_machine(self):
        _, output = self.show(report())
        self.assertIn(
            "**Linux x64:** Test CPU, 2 GHz, 4 logical cores, 8.0 GB RAM, g++ 13.3, Release build, 2026-01-02. "
            "Each row is 5 runs of at least 2.0 seconds. The risk rules declined 50 of 5,000 payments.",
            output,
        )

    def test_never_invents_a_memory_figure(self):
        _, output = self.show(report(memory=""))
        self.assertIn("| not measured |", output)

    def test_failing_benchmark_program_is_an_error(self):
        # Python itself does not know --workers, so it stops with an error just like a broken program
        code, output = self.show("", "--measure", sys.executable)
        self.assertEqual(code, 1)
        self.assertIn("the benchmark program failed", output)

    def test_rejects_fewer_than_five_runs(self):
        code, output = self.show(report(speeds=SPEEDS[:4]))
        self.assertEqual(code, 1)
        self.assertIn("4 runs, but at least 5 are needed", output)

    def test_rejects_missing_machine_details(self):
        code, output = self.show(report(CPU=""))
        self.assertEqual(code, 1)
        self.assertIn("missing machine details: CPU", output)

    def test_rejects_broken_reports(self):
        for text in ("", "no blank line\n", report(speeds=()), report(speeds=(0,) * 5)):
            with self.subTest(text=text[-40:]):
                self.assertEqual(self.show(text)[0], 1)

    def test_missing_report_is_an_error(self):
        self.assertEqual(self.run_script("does-not-exist.csv")[0], 1)

    def test_published_reports_pass_the_check(self):
        self.assertEqual(self.run_script("--check-readme")[0], 1)
        self.assertEqual(self.show(report(), "--publish")[0], 0)
        self.assertEqual(self.show(report(System="Windows x64"), "--publish")[0], 0)
        self.assertEqual(self.run_script("--check-readme")[0], 0)

        text = self.readme.read_text(encoding="utf-8")
        self.assertTrue(text.startswith("# Title\n\nBefore\n\n"))
        self.assertTrue(text.endswith("\n\nAfter\n"))
        self.assertNotIn("old", text)
        self.assertLess(text.index("**Linux x64:**"), text.index("**Windows x64:**"))

    def test_publishing_again_replaces_the_same_system(self):
        self.show(report(), "--publish")
        self.show(report(speeds=(70000,) * 5), "--publish")
        text = self.readme.read_text(encoding="utf-8")
        self.assertEqual(text.count("**Linux x64:**"), 1)
        self.assertIn("**70,000**", text)

    def test_check_catches_a_number_typed_in_by_hand(self):
        self.show(report(), "--publish")
        text = self.readme.read_text(encoding="utf-8")
        self.readme.write_text(text.replace("**30,000**", "**140,000**"), encoding="utf-8")
        code, output = self.run_script("--check-readme")
        self.assertEqual(code, 1)
        self.assertIn("do not match", output)

    def test_quick_runs_and_debug_builds_cannot_be_published(self):
        before = self.readme.read_text(encoding="utf-8")
        for text in (report(seconds=0.5), report(Build="Debug")):
            self.assertEqual(self.show(text)[0], 0)
            self.assertEqual(self.show(text, "--publish")[0], 1)
        self.assertEqual(self.readme.read_text(encoding="utf-8"), before)
        self.assertFalse((self.root / "benchmark_reports").exists())


if __name__ == "__main__":
    unittest.main()
