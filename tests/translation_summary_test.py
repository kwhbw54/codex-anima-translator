"""Exercise the summary CLI with text-free synthetic metrics."""

import json
from pathlib import Path
from subprocess import run
import sys
from tempfile import TemporaryDirectory
import unittest


SUMMARIZER = Path(sys.argv.pop(1))


def row(elapsed, lang="en", guard="preserved", checks=True, hints=0, **extra):
    return {
        "lang": lang, "completed": guard != "not_checked", "elapsed_ms": elapsed,
        "checks_passed": checks, "passed": checks and guard == "preserved",
        "quantity_guard": guard, "hints": hints, **extra,
    }


def run_summary(rows, grouped=False):
    with TemporaryDirectory() as directory:
        path = Path(directory) / "metrics.jsonl"
        path.write_text("".join(json.dumps(metrics) + "\n" for metrics in rows), encoding="utf-8")
        command = [sys.executable, str(SUMMARIZER), str(path)]
        if grouped:
            command.append("--grouped-runs")
        return run(command, capture_output=True, text=True, timeout=5)


class TranslationSummaryTest(unittest.TestCase):
    def test_completed_latencies_and_fallback_denominators(self):
        rows = [row(elapsed, semantic={"action": True}) for elapsed in range(10, 201, 10)]
        rows[1] = row(20, "ko", "mismatch", hints=1, semantic={"action": True})
        rows[3] = row(40, checks=False, semantic={"action": True, "polarity": False})
        rows[14] = row(150, "ko", "unverifiable", semantic={"action": True})
        rows.append(row(9000, "ko", "not_checked", checks=False, semantic={"action": None}))
        result = run_summary(list(reversed(rows)))
        self.assertEqual(result.returncode, 0, result.stderr)
        groups = json.loads(result.stdout)
        self.assertEqual(groups["total"], {
            "total": 21, "completed": 20, "incomplete": 1, "checks_passed": 19, "passed": 17,
            "hinted": 1, "mismatch": 1, "unverifiable": 1, "quantity_fallbacks": 2,
            "quantity_fallback_rate": 0.1, "median_ms": 105, "p95_ms": 190,
            "semantic": {"action": {"evaluated": 20, "passed": 20}, "polarity": {"evaluated": 1, "passed": 0}},
        })
        self.assertEqual(groups["ko"]["quantity_fallback_rate"], 1)
        self.assertEqual(groups["ko"]["median_ms"], 85)
        self.assertEqual(groups["ko"]["p95_ms"], 150)
        self.assertEqual(groups["en"]["passed"], 17)

    def test_runs_pool_repetitions_and_separate_dictionary_conditions(self):
        envelope = {"model": "synthetic:3b", "suite": "semantic", "dictionary": True}
        runs = [
            {**envelope, "repeat": 2, "metrics": [row(310, checks=False)]},
            {**envelope, "repeat": 1, "metrics": [row(10), row(90)]},
            {**envelope, "dictionary": False, "repeat": 1, "metrics": [row(13, "ko")]},
            {**envelope, "model": "synthetic:1b", "repeat": 1, "metrics": [row(8000, "en", "not_checked", False)]},
        ]
        result = run_summary(runs, grouped=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        summary = json.loads(result.stdout)["runs"]
        self.assertEqual(len(summary), 3)
        self.assertEqual(summary[0]["total"]["completed"], 0)
        for field in ("median_ms", "p95_ms", "quantity_fallback_rate"):
            self.assertIsNone(summary[0]["total"][field])
        self.assertEqual(summary[1]["total"]["median_ms"], 13)
        self.assertEqual(summary[2]["total"]["median_ms"], 90)
        self.assertEqual(summary[2]["total"]["p95_ms"], 310)
        self.assertEqual(summary[2]["total"]["passed"], 2)
        self.assertEqual((summary[2]["passed_min"], summary[2]["passed_max"]), (0, 2))
        self.assertEqual(summary[2]["repetitions"], [
            {"repeat": 1, "total": 2, "completed": 2, "passed": 2, "median_ms": 50, "p95_ms": 90},
            {"repeat": 2, "total": 1, "completed": 1, "passed": 0, "median_ms": 310, "p95_ms": 310},
        ])

    def test_invalid_or_text_bearing_rows_do_not_produce_partial_output(self):
        sentinel = "sensitive-case-text"
        invalid = (
            {**row(20), "translation": sentinel},
            {**row(20), "semantic": {sentinel: False}},
            {**row(20), "quantity_guard": "mismatch"},
            {**row(20), "elapsed_ms": True},
            {**row(20), "elapsed_ms": 1 << 63},
        )
        for bad_row in invalid:
            with self.subTest(index=invalid.index(bad_row)):
                result = run_summary([row(10), bad_row])
                self.assertEqual(result.returncode, 2)
                self.assertFalse(result.stdout)
                self.assertIn("line 2", result.stderr)
                self.assertNotIn(sentinel, result.stderr)

        envelope = {"model": "synthetic:3b", "suite": "semantic", "dictionary": True, "repeat": 1, "metrics": [row(10)]}
        duplicate = run_summary([envelope, envelope], grouped=True)
        self.assertEqual(duplicate.returncode, 2)
        self.assertIn("duplicate", duplicate.stderr)


if __name__ == "__main__":
    unittest.main()
