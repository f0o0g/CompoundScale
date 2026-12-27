from datetime import date
import json
from pathlib import Path
import unittest
from collector.__main__ import (accounts, annual_accounts, ANNUAL, capital, collect_earnings,
                                earnings_accounts, PILOT, quotes, reports, verified)


class Samples(unittest.TestCase):
    def test_revisions_keep_their_own_values(self):
        def income(stamp, value):
            return dict(REPORT_DATE="2025-12-31", NOTICE_DATE=stamp, UPDATE_DATE=None,
                        CURRENCY="CNY", PARENT_NETPROFIT=value)
        recent, old = income("2026-04-29", 120), income("2026-04-10", 100)
        balance = dict(old, TOTAL_PARENT_EQUITY=500)
        expected = [("2026-04-10", 100, 500), ("2026-04-29", 120, 500)]
        for rows in ([recent, old], [old, recent]):
            tables = {key: {"600010": []} for key in ANNUAL}
            tables["FINANCE_GINCOME"]["600010"] = rows
            tables["FINANCE_GBALANCE"]["600010"] = [balance]
            for records in (annual_accounts(tables, "600010", "2026-05-01", []),
                            accounts(rows, [balance], "600010", "2026-05-01")):
                self.assertEqual([(r["pub"], r["profit"], r["equity"]) for r in records], expected)
            before, = accounts(rows, [balance], "600010", "2026-04-20")
            self.assertEqual(before["profit"], 100)
        with self.assertRaises(ValueError):
            accounts([old, dict(old, PARENT_NETPROFIT=123)], [], "600010", "2026-05-01")

    def test_income_revisions(self):
        row = dict(REPORT_DATE="2025-09-30", NOTICE_DATE="2025-10-30",
                   UPDATE_DATE="2025-11-07", CURRENCY="CNY", OPERATE_INCOME=813568.1,
                   NETPROFIT=-12.3, PARENT_NETPROFIT=0)
        self.assertEqual(earnings_accounts([row], "600900", "2025-11-06", []), [])
        a = earnings_accounts([row, row], "600900", "2025-11-07", [])
        self.assertEqual(len(a), 1)
        self.assertEqual((a[0]["period"], a[0]["pub"]), ("2025-09-30", "2025-11-07"))
        self.assertEqual((a[0]["revenue"], a[0]["net_profit"], a[0]["profit"], a[0]["eps"]),
                         (813568.1, -12.3, 0, None))
        self.assertIn("600900", a[0]["source"])
        row.update(BASIC_EPS=0.34, PARENT_NETPROFIT=50)
        b = earnings_accounts([row], "600900", "2025-11-10", a)
        self.assertEqual(b[:1], a)
        self.assertEqual([(n["pub"], n["profit"]) for n in b], [("2025-11-07", 0), ("2025-11-10", 50)])
        self.assertEqual(earnings_accounts([row], "600900", "2025-11-11", b), b)
        row.update(UPDATE_DATE="2025-11-12", PARENT_NETPROFIT=62)
        c = earnings_accounts([row], "600900", "2025-11-12", b)
        self.assertEqual(c[:2], b)
        self.assertEqual(c[-1]["profit"], 62)
        self.assertEqual(earnings_accounts([row], "600900", "2025-11-08", c), a)

    def test_income_periods_and_conflicts(self):
        row = dict(REPORT_DATE="2025-03-31", NOTICE_DATE="2025-04-30",
                   UPDATE_DATE=None, CURRENCY="CNY", PARENT_NETPROFIT=10)
        dates = ["2024-03-31", "2024-06-30", "2024-09-30", "2024-12-31"]
        inputs = [dict(row, REPORT_DATE=stamp) for stamp in dates]
        inputs.extend([dict(row, CURRENCY="USD"), dict(row, NOTICE_DATE=None),
                       dict(row, REPORT_DATE="2024-08-31"), dict(row, NOTICE_DATE="2025-02-01")])
        self.assertEqual([n["period"] for n in earnings_accounts(inputs, "601600", "2025-05-01", [])], dates)
        with self.assertRaises(ValueError):
            earnings_accounts([row, dict(row, PARENT_NETPROFIT=80)], "601600", "2025-05-01", [])
        with self.assertRaises(ValueError):
            earnings_accounts([dict(row, PARENT_NETPROFIT=float("inf"))], "601600", "2025-05-01", [])

    def test_optional_income_data(self):
        class Dummy:
            def get(self, url):
                self.last_url = url
                return {"result": {"pages": 1, "count": 1, "data": [{"SECURITY_CODE": "600900"}]}}
        client = Dummy()
        start = date(2021, 12, 24)
        reports(client, "FINANCE_GCASHFLOW", ["600900"], start, annual=True)
        self.assertIn("NETCASH_OPERATE", client.last_url)
        reports(client, "FINANCE_GINCOME", ["600900"], start)
        self.assertNotIn("BASIC_EPS", client.last_url)
        old = {"600900": {"earnings": [{"pub": "2025-04-29"}, {"pub": "2025-07-31"}]}}
        data, warning = collect_earnings(client, ["600900"], start, "2025-05-01", old)
        self.assertIn("BASIC_EPS", client.last_url)
        self.assertEqual(data["600900"], [{"pub": "2025-04-29"}])
        self.assertTrue(warning)

    def test_yearly_snapshots(self):
        tables = {}
        for table, mapping in ANNUAL.items():
            f = {k: None for k in mapping.values()}
            f.update(REPORT_DATE="2024-12-31", NOTICE_DATE="2025-04-01",
                     UPDATE_DATE=None, CURRENCY="CNY")
            tables[table] = {"600900": [f]}
        flow = tables["FINANCE_GCASHFLOW"]["600900"][0]
        flow.update(UPDATE_DATE="2025-04-10", NETCASH_OPERATE=20, CONSTRUCT_LONG_ASSET=0)
        a = annual_accounts(tables, "600900", "2025-04-11", [])
        self.assertEqual(a[0]["pub"], "2025-04-10")
        self.assertEqual(a[0]["capex"], 0)
        self.assertIsNone(a[0]["revenue"])
        balance = tables["FINANCE_GBALANCE"]["600900"][0]
        balance.update(GOODWILL=0, TOTAL_CURRENT_ASSETS=15, TOTAL_CURRENT_LIAB=10)
        new = ("goodwill", "current_assets", "current_liabilities")
        old = [{k: v for k, v in a[0].items() if k not in new}]
        a = annual_accounts(tables, "600900", "2025-05-19", old)
        self.assertEqual(len(a), 1)
        self.assertEqual(a[0]["pub"], "2025-04-10")
        self.assertEqual([a[0][k] for k in new], [0, 15, 10])
        flow["NETCASH_OPERATE"] = 10
        b = annual_accounts(tables, "600900", "2025-05-20", a)
        self.assertEqual([(v["pub"],v["ocf"]) for v in b], [("2025-04-10",20),("2025-05-20",10)])
        self.assertEqual(annual_accounts(tables, "600900", "2025-05-21", b), b)

    def test_publication(self):
        row = dict(REPORT_DATE="2024-09-30", NOTICE_DATE="2024-10-30",
                   UPDATE_DATE="2025-01-02", CURRENCY="CNY", PARENT_NETPROFIT=1)
        self.assertEqual(accounts([row], [], "600900", "2024-12-31"), [])
        self.assertEqual(accounts([row], [], "600900", "2025-01-02")[0]["pub"], "2025-01-02")

    def test_capital(self):
        row = dict(END_DATE="2024-12-31", NOTICE_DATE="2024-12-30",
                   TOTAL_A_SHARES=80, TOTAL_SHARES=100, H_FREE_SHARE=10,
                   LIMITED_H_SHARES=10, INFO_CODE=None)
        self.assertEqual(capital([row], "601600", "2024-12-31")[0]["h"],20)
        self.assertEqual(capital([row], "601600", "2024-12-30"), [])

    def test_unadjusted_quotes_only(self):
        class Dummy:
            def get(self, url):
                return {"data":{"sh600900":{"qfqday":[["2025-10-30", "", "1"]]}}}
        with self.assertRaises(ValueError):
            quotes(Dummy(), "600900", date(2025,10,30), date(2025,10,31), [])

    def test_missing_distribution(self):
        with self.assertRaises(ValueError):
            verified("600900", [], "2025-10-31", [])
        rows = json.loads(Path("samples/dividends.json").read_bytes())
        self.assertEqual(rows["688472-2025-07-02"]["cash_a"],336425934.63)
        self.assertTrue(all(v["source"].startswith("https://static.cninfo.com.cn/") for v in rows.values()))
        self.assertTrue(all(date.fromisoformat(v["paid"]) >= date.fromisoformat(v["ex"]) for v in rows.values()))

    def test_cash_notes(self):
        notes = json.loads(Path("samples/restricted_cash.json").read_bytes())
        for code in PILOT:
            self.assertTrue(any(n["period"] == "2025-12-31" for n in notes[code]))
            for n in notes[code]:
                self.assertGreaterEqual(n["restricted_cash"], 0)
                self.assertGreaterEqual(date.fromisoformat(n["pub"]), date.fromisoformat(n["period"]))
                self.assertIn("#page=", n["source"])


if __name__ == "__main__":
    unittest.main()
