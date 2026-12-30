import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from collector.__main__ import digest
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

    def test_revisions_follow_business_identity_across_notice_urls(self):
        data = json.loads(EXAMPLE.read_bytes())
        ops = data["securities"][0]["operations"]
        original = dict(ops[0], source="https://example.invalid/initial")
        revised = dict(original, value=2020, source="https://example.invalid/revision", pub="2025-10-31 15:00")
        cancelled = dict(revised, source="https://example.invalid/cancel", pub="2025-10-31 15:00:01",
                         cancelled=True)
        del cancelled["value"]
        with TemporaryDirectory() as folder:
            paths = []
            for i, row in enumerate((cancelled, revised, original)):
                ops[:] = [row]
                path = Path(folder, f"{i}.json")
                path.write_text(json.dumps(data), encoding="utf-8")
                paths.append(path)
            for order in (paths, paths[::-1]):
                current, = collect(order, "600900", "20031118", "2025-10-31", ["operations"])
                self.assertEqual(current["source"], revised["source"])
                self.assertEqual(current["values"]["value"], 2020)
                self.assertEqual(collect(order, "600900", "20031118", "2025-11-01", ["operations"]), [])
            data["provider"] = "独立来源"
            paths[-1].write_text(json.dumps(data), encoding="utf-8")
            independent, = collect(paths, "600900", "20031118", "2025-11-01", ["operations"])
            self.assertEqual(independent["provider"], "独立来源")

    def test_independent_sources_and_scopes_keep_their_own_rights(self):
        data = json.loads(EXAMPLE.read_bytes())
        ops = data["securities"][0]["operations"]
        first = dict(ops[0], source="https://example.invalid/a")
        with TemporaryDirectory() as folder:
            paths = []
            for i, row in enumerate((first, dict(first, source="https://example.invalid/b"),
                                     dict(first, source="https://independent.invalid/a", value=10),
                                     dict(first, scope="单厂口径", value=50))):
                data["terms"]["cloud"] = i != 1
                ops[:] = [row]
                path = Path(folder, f"{i}.json")
                path.write_text(json.dumps(data), encoding="utf-8")
                paths.append(path)
            for order in (paths, paths[::-1]):
                rows = collect(order, "600900", "20031118", "2025-10-31", ["operations"])
                self.assertEqual(len(rows), 3)
                self.assertEqual({r["values"]["value"]: r["cloud"] for r in rows},
                                 {2000: False, 10: True, 50: True})

    def test_same_attachment_does_not_mask_conflicting_extractions(self):
        data = json.loads(EXAMPLE.read_bytes())
        row = data["securities"][0]["operations"][0]
        with TemporaryDirectory() as folder:
            notice = Path(folder, "notice.txt")
            notice.write_bytes(b"synthetic evidence")
            row.update(raw_path=notice.name, raw_sha256=digest(notice.read_bytes()), locator="p. 3")
            paths = []
            for value in (2000, 2001):
                row["value"] = value
                path = Path(folder, f"{value}.json")
                path.write_text(json.dumps(data), encoding="utf-8")
                paths.append(path)
            with self.assertRaisesRegex(ValueError, "版本冲突"):
                collect(paths, "600900", "20031118", "2025-10-31", ["operations"])
