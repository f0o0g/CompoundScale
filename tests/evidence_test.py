"""V1.3 original notices, business-date revisions and exchange roster replay. Offline only."""
import contextlib
from datetime import date
from io import BytesIO, StringIO
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from collector import evidence, history
from collector.__main__ import Downloads, digest, write_json
from collector.bulk import BALANCE, BONUS, CAPITAL, FLOW, INCOME, assemble, previous_batch
from collector.refresh import Refresh
from collector.universe import snapshot


def archive(path, batch, originals=()):
    path.mkdir(exist_ok=True)
    write_json(path / "batch.json", batch)
    files = [dict(path="batch.json", sha256=digest((path / "batch.json").read_bytes())), *originals]
    write_json(path / "manifest.json", dict(complete=True, files=files))


class Evidence(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.base = self.root / "base"
        self.path = self.root / "evidence.json"
        self.output = self.root / "checked"
        self.asof = "2025-10-31"
        self.code = "600010"
        self.stock = dict(code=self.code, name="示例", listed="2000-01-01", shares=[], filings=[],
                          dividends=[], quotes=[dict(date=self.asof, close=12)])
        self.batch = dict(as_of=self.asof, complete=True, universe="sse_a", securities=[self.stock])
        archive(self.base, self.batch)
        self.original = b"synthetic implementation notice"
        (self.root / "notice.pdf").write_bytes(self.original)
        self.ref = dict(source="https://example.invalid/notice.pdf", raw_sha256=digest(self.original),
                        raw_path="notice.pdf", locator="第 2 页，实施情况")
        self.filing = dict(self.ref, period="2024-12-31", pub="2025-03-28T14:30", profit=123, equity=456)
        self.cap = dict(self.ref, date="2025-03-01", pub="2025-02-28", a=10000, h=900, other=100, total=11000)
        self.event = dict(self.ref, id="600010-period-2024-12-31", year=2024, pub="2025-05-06 18:00:00",
                          record="2025-05-09", ex="2025-05-12", paid="2025-05-12", record_a=10000,
                          buyback_a=100, base_a=9900, per_ten=1.2, cash_a=1188)
        self.review = dict(self.ref, since="2024-01-01", until=self.asof, pub="2025-10-31 14:59:59",
                           ids=[self.event["id"]], zero=False)

    def write(self, **tables):
        stock = dict(code=self.code, listed="2000-01-01", **tables)
        write_json(self.path, dict(reviewed=True, units={"amount": "CNY", "shares": "shares"},
                                   securities=[stock]))

    def refuse(self, **tables):
        self.write(**tables)
        with TemporaryDirectory(dir=self.root) as directory:
            with self.assertRaises((ValueError, KeyError)):
                evidence.supplement(self.base, Path(directory), self.path)
            self.assertFalse((Path(directory) / "manifest.json").exists())

    def test_cli_filing_share_revisions_withdrawals_and_repeat(self):
        revised = dict(self.filing, profit=125, pub="2025-04-01 15:00:01")
        withdrawn = dict(self.ref, period=revised["period"], pub="2025-04-02", cancelled=True)
        self.write(filings=[withdrawn, revised, self.filing],
                   shares=[self.cap, dict(self.ref, date=self.cap["date"], pub="2025-03-06", cancelled=True)],
                   dividends=[self.event], dividend_reviews=[self.review])
        args = ["evidence", "--previous", str(self.base), "--output", str(self.output), "--input", str(self.path)]
        with patch("sys.argv", args), contextlib.redirect_stdout(StringIO()):
            self.assertEqual(evidence.main(), 0)
        checked = previous_batch(self.output)
        stock = checked["securities"][0]
        self.assertEqual([r["profit"] for r in stock["filings"]], [123, 125, None])
        self.assertEqual(stock["filings"][0]["pub"], "2025-03-28 14:30:00")
        self.assertEqual(stock["filings"][1]["pub"], "2025-04-01 15:00:01")
        self.assertTrue(stock["filings"][2]["cancelled"])
        self.assertTrue(stock["shares"][1]["cancelled"])
        self.assertTrue(stock["has_h"])
        self.assertEqual(stock["dividend_reviews"][0]["ids"], [self.event["id"]])
        self.assertNotIn("dividend_since", stock)
        self.assertEqual(len(checked["evidence_files"]), 1)
        self.assertEqual((self.output / stock["shares"][0]["raw_path"]).read_bytes(), self.original)
        self.assertEqual(previous_batch(self.base), self.batch)
        duplicate = self.root / "duplicate"
        result = evidence.supplement(self.output, duplicate, self.path)
        self.assertEqual(result["unchanged"], 7)
        self.assertEqual((self.output / "batch.json").read_bytes(), (duplicate / "batch.json").read_bytes())

    def test_no_future_data_duplicate_versions_or_invented_zeros(self):
        for bad in (dict(self.filing, period="2025-09-30"), dict(self.filing, pub="2025-11-01"),
                    dict(self.filing, profit=None, equity=None), dict(self.filing, profit=True),
                    dict(self.filing, pub="2025-03-28 24:00"), dict(self.filing, cancelled=True)):
            self.refuse(filings=[bad])
        self.refuse(filings=[self.filing, dict(self.filing, pub="2025-03-28 14:30:00", profit=900)])
        self.refuse(shares=[dict(self.cap, total=10000)])
        self.refuse(shares=[dict(self.cap, a=10000.5, total=11000.5)])
        self.refuse(dividends=[dict(self.ref, id="unknown", pub=self.asof, cancelled=True)])
        self.refuse(dividend_reviews=[dict(self.review, ids=[])])
        self.refuse(dividend_reviews=[dict(self.review, ids=[], zero=True, pub="2025-09-01")])
        self.write(dividend_reviews=[dict(self.review, ids=[], zero=True)])
        evidence.supplement(self.base, self.output, self.path)
        self.assertTrue(previous_batch(self.output)["securities"][0]["dividend_reviews"][0]["zero"])

    def test_payout_arithmetic_and_eligibility(self):
        for bad in (dict(cash_a=1188.01), dict(cash_a=0), dict(cash_a=True), dict(buyback_a=-1),
                    dict(record_a=9900), dict(base_a=10000), dict(record=self.event["ex"]),
                    dict(paid="2025-05-11"), dict(paid="2025-11-01"), dict(year=2026),
                    dict(base_a=10**15, record_a=10**15, buyback_a=0, per_ten=10**16)):
            self.refuse(dividends=[dict(self.event, **bad)])
        self.refuse(dividends=[self.event, dict(self.event, id="alias")])
        self.refuse(dividends=[self.event], dividend_reviews=[dict(self.review, ids=[], zero=True)])
        self.refuse(dividends=[self.event], dividend_reviews=[dict(self.review, ids=self.review["ids"] * 2)])
        self.refuse(dividends=[self.event], dividend_reviews=[dict(self.review, pub="2025-05-06 17:59:59")])
        self.refuse(dividends=[dict(self.event, pub="2025-05-06")],
                    dividend_reviews=[dict(self.review, pub="2025-05-06 14:59:59")])
        self.write(dividends=[dict(self.event, per_ten=0.0005, base_a=100, record_a=200, cash_a=0.01)],
                   dividend_reviews=[dict(self.review, pub="2025-05-13")])
        evidence.supplement(self.base, self.output, self.path)
        self.assertEqual(previous_batch(self.output)["securities"][0]["dividends"][0]["cash_a"], 0.01)

    def test_unverified_vendor_event_requires_original_and_stable_identity(self):
        self.stock["dividends"] = [{key: self.event[key] for key in ("id", "ex", "pub", "per_ten", "year")}]
        archive(self.base, self.batch)
        self.refuse(dividend_reviews=[self.review])
        self.write(dividends=[self.event], dividend_reviews=[self.review])
        result = evidence.supplement(self.base, self.output, self.path)
        self.assertEqual(result["updated"], 1)
        event, = previous_batch(self.output)["securities"][0]["dividends"]
        self.assertTrue(event["verified"])
        self.assertEqual(event["cash_a"], 1188)

    def test_recheck_after_revision_and_cancellation(self):
        revision = dict(self.event, pub="2025-06-01", per_ten=2, cash_a=1980)
        cancelled = dict(self.ref, pub="2025-07-01", cancelled=True, id=self.event["id"])
        self.refuse(dividends=[self.event, revision, cancelled], dividend_reviews=[self.review])
        self.write(dividends=[self.event, revision, cancelled],
                   dividend_reviews=[dict(self.review, pub="2025-05-30"),
                                     dict(self.review, pub="2025-06-02"),
                                     dict(self.review, zero=True, ids=[])])
        evidence.supplement(self.base, self.output, self.path)
        stock = previous_batch(self.output)["securities"][0]
        self.assertEqual([d.get("cash_a") for d in stock["dividends"]], [1188, 1980, None])
        self.assertEqual(len(stock["dividend_reviews"]), 3)
        self.assertEqual(stock["dividends"][-1]["ex"], self.event["ex"])

    def test_evidence_integrity_and_identity(self):
        for patch_fields in (dict(raw_path="../notice.pdf"), dict(locator=" "), dict(raw_sha256="0" * 64),
                             dict(source="https://user:secret@example.invalid"), dict(source="not-public")):
            self.refuse(filings=[dict(self.filing, **patch_fields)])
        self.write(filings=[self.filing])
        original = json.loads(self.path.read_bytes())
        for malformed in (dict(original, reviewed=False), dict(original, units={"amount": "CNY"}),
                          dict(original, securities=[dict(original["securities"][0], listed="2000-02-01")])):
            write_json(self.path, malformed)
            with self.assertRaises(ValueError):
                evidence.supplement(self.base, self.output, self.path)
        write_json(self.path, original)
        evidence.supplement(self.base, self.output, self.path)
        path, = self.output.glob("evidence-*.bin")
        path.write_bytes(b"changed")
        with self.assertRaises(ValueError):
            evidence.supplement(self.output, self.root / "again", self.path)

    def test_daily_and_history_do_not_undo_checked_corrections(self):
        self.write(filings=[self.filing], shares=[self.cap], dividend_reviews=[self.review],
                   dividends=[self.event])
        evidence.supplement(self.base, self.output, self.path)
        old = previous_batch(self.output)
        vendor = dict(REPORT_DATE=self.filing["period"], NOTICE_DATE=self.filing["pub"][:10],
                      PARENT_NETPROFIT=1000, TOTAL_PARENT_EQUITY=1000, CURRENCY="CNY")
        shares = dict(END_DATE=self.cap["date"], NOTICE_DATE=self.cap["pub"], TOTAL_SHARES=9999,
                      TOTAL_A_SHARES=9999, H_FREE_SHARE=0, LIMITED_H_SHARES=0, INFO_CODE="")
        payout = dict(REPORT_DATE=self.filing["period"], EX_DIVIDEND_DATE=self.event["ex"],
                      NOTICE_DATE=self.event["pub"][:10], PRETAX_BONUS_RMB=1.2, ASSIGN_PROGRESS="实施分配")
        tables = {key: {self.code: [row]} for key, row in ((INCOME, vendor), (BALANCE, vendor),
                  (FLOW, vendor), (CAPITAL, shares), (BONUS, payout))}
        latest = dict(self.stock, quotes=[dict(date="2025-11-03", close=12)])
        assemble([latest], "2025-11-03", old, tables, {})
        history._statements(latest, tables, 2021, self.asof)
        for key in ("filings", "shares", "dividends", "dividend_reviews"):
            self.assertEqual(latest[key], old["securities"][0][key])

    def test_checked_payout_keeps_custom_id_across_daily_and_backfill(self):
        manual = dict(self.event, id="annual-2024")
        self.write(dividends=[manual], dividend_reviews=[dict(self.review, ids=[manual["id"]])])
        evidence.supplement(self.base, self.output, self.path)
        old = previous_batch(self.output)
        stock = old["securities"][0]
        payout = dict(REPORT_DATE="2024-12-31", NOTICE_DATE="2025-05-06", EX_DIVIDEND_DATE=manual["ex"],
                      PRETAX_BONUS_RMB=1.2, ASSIGN_PROGRESS="实施分配")
        tables = {k: {} for k in (INCOME, BALANCE, CAPITAL, FLOW)}
        tables[BONUS] = {self.code: [payout]}
        fresh = dict(self.stock, quotes=[dict(date="2025-11-03", close=10)])
        assemble([fresh], "2025-11-03", old, tables, {})
        historical = dict(stock)
        history._statements(historical, tables, 2021, self.asof)
        for row in (fresh, historical):
            self.assertEqual(row["dividends"], stock["dividends"])
            self.assertEqual(row["dividend_reviews"], stock["dividend_reviews"])
            self.assertEqual(row["dividend_aliases"], {self.event["id"]: manual["id"]})

        # The next snapshot can contain only a revised notice, without the
        # original date or rate that established the report-period link.
        tables[BONUS][self.code] = [dict(payout, NOTICE_DATE="2025-05-07", PRETAX_BONUS_RMB=2,
                                         EX_DIVIDEND_DATE="2025-05-13")]
        updated = dict(self.stock, quotes=[dict(date="2025-11-04", close=10)])
        assemble([updated], "2025-11-04", dict(old, securities=[fresh]), tables, {})
        self.assertEqual([(d["id"], d["per_ten"]) for d in updated["dividends"]],
                         [(manual["id"], 1.2), (manual["id"], 2)])
        self.assertNotIn("verified", updated["dividends"][-1])
        self.assertNotIn("cash_a", updated["dividends"][-1])

        # A later manual correction must use the reviewed ID, not its alias.
        self.stock.update(fresh)
        archive(self.base, self.batch)
        self.refuse(dividends=[dict(self.event, per_ten=2, cash_a=1980, pub="2025-05-08")])

    def test_history_manifest_preserves_originals(self):
        self.write(filings=[self.filing])
        evidence.supplement(self.base, self.output, self.path)
        old = previous_batch(self.output)
        folder = self.root / "history"
        folder.mkdir()
        write_json(folder / "base.json", old)
        entry = dict(quotes=[dict(date="2025-10-30", close=11)], source="old", errors=[])
        part = folder / "group-0.json"
        write_json(part, dict(entries={self.code: entry}, tables={}))
        group = dict(path=part.name, sha256=digest(part.read_bytes()))
        write_json(folder / "download.json", dict(groups=[group], files=[], calendar=None, first=2020))
        request = dict(as_of=self.asof, start="2025-10-30", end=self.asof,
                       tasks={self.code: self.stock["listed"]})
        with self.assertRaises(ValueError):
            history.merge(folder, request)
        history.merge(folder, request, self.output)
        current = previous_batch(folder)
        self.assertEqual(current["evidence_files"], old["evidence_files"])
        for name, sha in current["evidence_files"].items():
            self.assertEqual(digest((folder / name).read_bytes()), sha)

    def test_two_board_roster_verified_from_originals_only(self):
        stamp = "2025-10-30"
        day = self.root / "archive"
        day.mkdir()
        def page(code, board):
            row = dict(A_STOCK_CODE=code, STOCK_TYPE=board, LIST_DATE="20000101", DELIST_DATE="-")
            return dict(pageHelp=dict(total=1, pageCount=1, pageNo=1, data=[row]))

        feed = dict(date=20251030, time=153000, begin=0, end=2, total=2,
                    list=[[code, code, 10, 100, "E110", 10, 11, 9, 1000] for code in (self.code, "688001")])
        client = Downloads(day, 0)
        responses = [BytesIO(json.dumps(obj).encode()) for obj in (feed, page(self.code, "1"), page("688001", "8"))]
        with patch("collector.universe.urlopen", side_effect=responses):
            _, stocks = snapshot(client, date.fromisoformat(stamp), refresh=Refresh("close", stamp))
        old = dict(self.batch, as_of=stamp, roster_date=stamp, roster_count=2, securities=stocks)
        archive(day, old, client.index.values())
        result = evidence.supplement(self.base, self.output, rosters=[day])
        self.assertEqual(result["rosters"], 1)
        current = previous_batch(self.output)
        self.assertEqual(current["rosters"][stamp]["members"], {self.code: "2000-01-01", "688001": "2000-01-01"})
        self.assertEqual(len(current["evidence_files"]), 3)
        self.assertEqual(current["securities"][0]["quotes"], self.stock["quotes"])
        archive(day, dict(old, roster_count=1), client.index.values())
        with self.assertRaises(ValueError):
            evidence.supplement(self.base, self.root / "wrong-date", rosters=[day])
        archive(day, old, list(client.index.values())[1:])
        with self.assertRaises(ValueError):
            evidence.supplement(self.base, self.root / "no-close", rosters=[day])


if __name__ == "__main__":
    unittest.main()
