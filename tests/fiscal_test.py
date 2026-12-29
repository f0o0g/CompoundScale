import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from collector.fiscal import collect

EXAMPLE = Path("samples/source-trial/example.json")


class FiscalCollectionTest(unittest.TestCase):
    def test_local_selection_and_dedup(self):
        rows = collect([EXAMPLE, EXAMPLE], "600900", "20031118", "2025-10-31", ["filings", "operations"])
        self.assertEqual(len(rows), 3)
        self.assertEqual(rows[0]["values"]["profit"], 28192874494.95)
        self.assertTrue(all(len(r["sha256"]) == 64 for r in rows))
        self.assertEqual(collect([EXAMPLE], "600900", "20031118", "2025-10-30", ["operations"]), [])

    def test_identity_and_rights(self):
        with self.assertRaises(ValueError):
            collect([EXAMPLE], "600900", "20031119", "2025-10-31", ["filings"])
        data = json.loads(EXAMPLE.read_bytes())
        data["terms"]["export"] = False
        with TemporaryDirectory() as folder:
            path = Path(folder, "input.json")
            path.write_text(json.dumps(data), encoding="utf-8")
            with self.assertRaises(ValueError):
                collect([path], "600900", "20031118", "2025-10-31", ["filings"])

    def test_cancel_before_filter(self):
        data = json.loads(EXAMPLE.read_bytes())
        ops = data["securities"][0]["operations"]
        ops.append(dict(ops[0], pub="2025-10-31 15:00", cancelled=True))
        del ops[-1]["value"]
        with TemporaryDirectory() as folder:
            path = Path(folder, "input.json")
            path.write_text(json.dumps(data), encoding="utf-8")
            rows = collect([path], "600900", "20031118", "2025-10-31", ["operations"])
        self.assertEqual([r["values"]["field"] for r in rows], ["weighted_shares"])
