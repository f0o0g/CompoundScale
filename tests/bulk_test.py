"""Offline V1.0 collector checks. No market credentials or personal data."""
import json
from datetime import date
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from collector.bulk import (BALANCE, BONUS, CAPITAL, FLOW, INCOME, TABLES, assemble,
                            collect_market, distributions, fetch_inputs, fetch_table, market_evidence, merge_versions, previous_batch,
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
    @patch("collector.bulk.fetch_table")
    def test_early_year_cash_flow_window(self, fetch):
        fetch.return_value = {}
        for month, first in (("01", 2025), ("04", 2025), ("05", 2026)):
            for backfill in (False, True):
                fetch.reset_mock()
                fetch_inputs(None, f"2027-{month}-04", backfill=backfill)
                flows = [c for c in fetch.call_args_list if c.args[1] == FLOW]
                self.assertEqual([c.args[2:] for c in flows if len(c.args) == 3], [(first,)] * 4)
                self.assertEqual([c.args[2:] for c in flows if len(c.args) == 4],
                                 [(2016, first)] * (4 if backfill else 0))

    def test_corrected_ex_date_keeps_identity_and_other_periods(self):
        a = event()
        b = event("2025-06-30", 1)
        old = distributions("600010", [a, b], [], [], "2024-01-01", "2026-06-19")
        correction = dict(a, EX_DIVIDEND_DATE="2026-06-22")
        for first in (old, [dict(r, id="600010-2025-12-31-2026-06-19") if r["per_ten"]==2 else r for r in old]):
            rows = distributions("600010", [correction, b], [], first, "2024-01-01", "2026-06-23")
            self.assertEqual(len(rows), 3)
            latest = {r["id"]: r for r in rows}
            self.assertEqual(sorted((v["ex"], v["per_ten"]) for v in latest.values()),
                             [("2026-06-19", 1), ("2026-06-22", 2)])
            self.assertEqual(distributions("600010", [correction, b], [], rows, "2024-01-01", "2026-06-24"), rows)

    def test_preserves_rosters_calendar_and_observed_absence(self):
        tables = {k: {} for k in (INCOME, BALANCE, CAPITAL, BONUS, FLOW)}
        prior, today, next_day = "2026-06-16", "2026-06-17", "2026-06-18"
        codes = [str(600200 + i) for i in range(55)]
        stocks = [company(c, prior) for c in codes]
        previous = dict(as_of=prior, universe="sse_a", securities=stocks,
                        calendar=dict(source="exchange", dates=["2026-06-15", prior]),
                        rosters={prior: dict(source="exchange", members=dict.fromkeys(codes, "1999-11-10"))})
        current = [company(c, today) for c in codes[1:]]
        rosters, calendar = market_evidence(previous, current, today)
        self.assertEqual(rosters[prior], previous["rosters"][prior])
        self.assertNotIn(codes[0], rosters[today]["members"])
        self.assertEqual(calendar["dates"], ["2026-06-15", prior, today])
        self.assertIn("exchange", calendar["source"])
        assemble(current, today, previous, tables, {})
        self.assertIsNone(current[-1]["delisted"])
        self.assertEqual(current[-1]["absence_observed"], today)
        intermediate = dict(as_of=today, universe="sse_a", securities=current, rosters=rosters)
        restored = [company(c, next_day) for c in codes]
        assemble(restored, next_day, intermediate, tables, {})
        self.assertFalse(restored[0].get("absence_observed"))
        self.assertEqual([q["date"] for q in restored[0]["quotes"]], [prior, next_day])
        with self.assertRaises(ValueError):
            market_evidence(intermediate, restored, today)
        with self.assertRaises(ValueError):
            assemble([dict(restored[0], listed="2001-01-01")], next_day, intermediate, tables, {})

    def test_daily_batch_persists_backfilled_evidence(self):
        codes = [str(c) for c in (*range(603000, 604000), *range(605000, 605500), *range(688480, 688981))]
        old, today = "2026-12-31", "2027-01-04"
        members = dict.fromkeys(codes, "1999-11-10")
        roster = dict(source="exchange", members=members)
        previous = dict(as_of=old, universe="sse_a", roster_date=old, roster_count=len(codes),
                        calendar=dict(source="benchmark", dates=["2026-12-30", old]),
                        rosters={old: roster}, securities=[company(c, old) for c in codes])
        annual = dict(REPORT_DATE="2025-12-31", NOTICE_DATE="2026-04-10", CURRENCY="CNY",
                      PARENT_NETPROFIT=100, TOTAL_PARENT_EQUITY=500, NETCASH_OPERATE=120)
        capital = dict(END_DATE=old, NOTICE_DATE=old, TOTAL_SHARES=1000, TOTAL_A_SHARES=1000,
                       H_FREE_SHARE=0, LIMITED_H_SHARES=0, INFO_CODE=None)
        tables = {key: dict.fromkeys(codes, [annual]) for key in (INCOME, BALANCE, FLOW)}
        tables.update({CAPITAL: dict.fromkeys(codes, [capital]), BONUS: {}})
        snapshot = (today, [company(c, today) for c in codes])
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            with patch("collector.bulk.previous_batch", return_value=previous), \
                    patch("collector.bulk.snapshot", return_value=snapshot), \
                    patch("collector.bulk.fetch_inputs", return_value=tables), \
                    patch("collector.bulk.index_snapshot"), patch("collector.bulk.reports", return_value={}), \
                    patch("collector.bulk.progress"):
                collect_market(folder, date.fromisoformat(today))
            batch = previous_batch(folder)
        self.assertEqual(batch["rosters"][old], roster)
        self.assertEqual(batch["rosters"][today]["members"], members)
        self.assertEqual(batch["calendar"]["dates"], ["2026-12-30", old, today])
        self.assertEqual(batch["securities"][0]["financials"][0]["ocf"], 120)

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
        canonical = dict(result[0], cash_a=18000)
        for checked, before in (([canonical], result), ([], [canonical, result[1]])):
            self.assertEqual(distributions("600010", rows, checked, before, "2024-01-01", "2026-06-20"),
                             [canonical, result[1]])
        with self.assertRaises(ValueError):
            distributions("600010", [a, event(amount=3)], [], [], "2024-01-01", "2026-06-20")

    def test_reconcile_vendor_duplicates_without_reviving_cancelled_payout(self):
        def merge(before, rows):
            return distributions("600010", rows, [], before, "2024-01-01", "2026-06-25")

        vendor, = merge([], [event()])
        original = dict(vendor, id="annual", pub=vendor["pub"] + " 18:00:00", verified=True, cash_a=1000)
        revised = dict(original, pub="2026-06-12", per_ten=3, cash_a=1500)
        cancelled = dict(id="annual", year=2025, pub="2026-06-15", ex=vendor["ex"], verified=True, cancelled=True)
        verified = [original, revised, cancelled]
        for extra in ([], [vendor], [dict(vendor, id="600010-2025-12-31-2026-06-19")]):
            self.assertEqual(merge(verified + extra, [event()]), verified)
            self.assertEqual(merge(verified + extra, []), verified)

        # Two periods on one ex-date can both be genuine. If all available
        # notice fields match one custom ID, fail instead of dropping a payout.
        other = event("2025-06-30")
        self.assertEqual(len(merge([original], [event(), dict(other, PRETAX_BONUS_RMB=1)])), 2)
        self.assertEqual(len(merge([original], [event(), dict(other, NOTICE_DATE="2026-06-10")])), 2)
        self.assertEqual(len(merge([dict(original, id=vendor["id"])], [event(), other])), 2)
        with self.assertRaisesRegex(ValueError, "多个报告期"):
            merge([original], [event(), other])
        with self.assertRaisesRegex(ValueError, "公告日不符"):
            merge([original], [dict(event(), NOTICE_DATE="2026-06-10")])
        for correction in (event(amount=3), dict(event(amount=3), NOTICE_DATE="2026-06-12"),
                           dict(event(), EX_DIVIDEND_DATE="2026-06-20")):
            with self.assertRaisesRegex(ValueError, "更正"):
                merge([original], [correction])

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
