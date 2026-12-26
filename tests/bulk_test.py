"""Offline V1.0 collector checks. No market credentials or personal data."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from collector.bulk import (BALANCE, BONUS, CAPITAL, FLOW, INCOME, TABLES, assemble,
                            distributions, fetch_table, merge_versions, previous_batch,
                            share_records)


class FakeClient:
    def __init__(self, pages):
        self.pages = iter(pages)
        self.urls = []

    def get(self, url):
        self.urls.append(url)
        return {"result": next(self.pages)}


def event(period="2025-12-31", amount=2):
    return dict(SECURITY_CODE="600010", EX_DIVIDEND_DATE="2026-06-19",
                REPORT_DATE=period, NOTICE_DATE="2026-06-11", PRETAX_BONUS_RMB=amount,
                ASSIGN_PROGRESS="实施分配", TOTAL_SHARES=100000)


def company(code, day):
    return dict(code=code, name=code, industry="制造业", listed="1999-11-10",
                quotes=[dict(date=day, close=10)])


class Bulk(unittest.TestCase):
    @patch("collector.bulk.progress")
    def test_market_pagination(self, _progress):
        def page(code):
            return dict(count=2, pages=2, data=[dict(event(), SECURITY_CODE=code)])

        first, second = page("600010"), page("688001")
        client = FakeClient([first, second])
        result = fetch_table(client, BONUS, 2024)
        self.assertEqual(list(result), ["600010", "688001"])
        self.assertIn("pageNumber=2", client.urls[-1])
        self.assertNotIn("DIVIDENT_RATIO", client.urls[0])
        for invalid in (first, dict(second, pages=1), dict(second, count=3), dict(second, data=[]),
                        dict(second, data=[dict(SECURITY_CODE="688001")]), page("900001")):
            with self.assertRaises(ValueError):
                fetch_table(FakeClient([first, invalid]), BONUS, 2024)

    def test_cash_events_are_not_aggregate_estimates(self):
        a, b = event(), event("2026-03-31", 1)
        rows = [a, b, dict(a, ASSIGN_PROGRESS="董事会预案"), event("2025-09-30", 0)]
        result = distributions("600010", rows, [], [], "2024-01-01", "2026-06-20")
        self.assertEqual(len(result), 2)
        self.assertEqual(sum(v["per_ten"] for v in result), 3)
        self.assertFalse(any("base_a" in v or "cash_a" in v for v in result))
        official = dict(result[0], id="verified", cash_a=18000)
        merged = distributions("600010", rows, [official], result, "2024-01-01", "2026-06-20")
        self.assertEqual(len(merged), 2)
        self.assertIn(official, merged)
        with self.assertRaises(ValueError):
            distributions("600010", [a, event(amount=3)], [], [], "2024-01-01", "2026-06-20")

    def test_class_and_restatement(self):
        row = dict.fromkeys(TABLES[CAPITAL].split(","))
        row.update(END_DATE="2024-12-31", NOTICE_DATE="2025-01-09",
                   TOTAL_SHARES=1000, TOTAL_A_SHARES=800, H_FREE_SHARE=50)
        cap, = share_records([row], "600010", "2026-06-20")
        self.assertEqual((cap["a"], cap["total"], cap["other"]), (800, 1000, 150))
        original = dict(period="2025-12-31", pub="2026-04-02", profit=100)
        corrected = dict(original, profit=120)
        data = merge_versions([original], [corrected], "period", "2026-06-20")
        self.assertEqual(data, [original, dict(corrected, pub="2026-06-20")])
        self.assertEqual(merge_versions(data, [corrected], "period", "2026-06-21"), data)

    def test_preserves_old_closes_and_prevents_hindsight(self):
        tables = {k: {} for k in (INCOME, BALANCE, CAPITAL, BONUS, FLOW)}
        prev = [company("600010", "2026-06-16"), company("600011", "2026-06-16")]
        before = dict(as_of="2026-06-16", securities=prev)
        today = [company("600010", "2026-06-17"), company("688001", "2026-06-17")]
        history = assemble(today, "2026-06-17", before, tables, {})
        self.assertEqual(history, {"2026-06-17": 2})
        self.assertEqual(len(today[0]["quotes"]), 2)
        self.assertEqual(today[0]["coverage_from"], "2026-06-16")
        self.assertEqual(today[1]["coverage_from"], "2026-06-17")
        self.assertEqual(today[2]["absence_observed"], "2026-06-17")
        self.assertEqual(today[2]["quotes"], prev[1]["quotes"])
        for records, cutoff in [([today[0], today[0]], "2026-06-18"), ([], "2026-06-15")]:
            with self.assertRaises(ValueError):
                assemble(records, cutoff, before, tables, {})

    def test_failed_previous_checksum(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "batch.json").write_text("{}")
            (root / "manifest.json").write_text(json.dumps({
                "complete": True, "files": [{"path": "batch.json", "sha256": "bad"}]}))
            with self.assertRaises(ValueError):
                previous_batch(root)


if __name__ == "__main__":
    unittest.main()
