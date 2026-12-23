"""Exercise the local 0x001F summary with synthetic, non-identifying records."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


SCRIPT = Path(sys.argv.pop(1))


def record(sequence, session="synthetic-session", **values):
    row = dict(time=f"2026-01-01T09:00:0{sequence}.000+09:00", opcode="0x001F", speaker="unknown",
               session=session, sequence=sequence, layout_valid=True, test_format=False, prefix_group=1)
    row.update(values)
    return json.dumps(row) + "\n"


class NormalSummaryTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.log = Path(folder.name) / "normal-001f.jsonl"

    def summary(self, *options):
        return subprocess.run([sys.executable, "-B", str(SCRIPT), str(self.log.parent), *options],
                              capture_output=True, text=True, timeout=5)

    def test_rotation_since_and_session_scoped_groups(self):
        previous = self.log.with_name(self.log.name + ".1")
        previous.write_text(record(1) + record(2) + record(3, test_format=True), encoding="utf-8")
        self.log.write_text(record(3, test_format=True) + record(4) + record(5, session="another") +
                            record(6, layout_valid=False) + record(7, prefix_group=None) +
                            record(8, prefix_group=None) + '{"bad":"private"}\n{"incomplete":', encoding="utf-8")
        result = self.summary("--since", "2026-01-01T00:00:02+00:00")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout), {
            "total": 7, "candidates": 5, "test_format": 1, "layout_mismatch": 1, "invalid_records": 1,
            "repeated_candidate_groups": 1, "speaker": "unknown",
            "latest_candidate_times": [f"2026-01-01T09:00:0{n}.000+09:00" for n in (2, 4, 5, 7, 8)],
        })
        later = self.summary("--since", "2026-01-01T09:00:04+09:00")
        self.assertEqual(json.loads(later.stdout)["repeated_candidate_groups"], 0)

    def test_no_log_is_not_an_empty_log(self):
        self.assertNotEqual(self.summary().returncode, 0)
        self.log.touch()
        self.assertEqual(json.loads(self.summary().stdout)["total"], 0)
        self.assertNotEqual(self.summary("--since", "2026-01-01").returncode, 0)


if __name__ == "__main__":
    unittest.main()
