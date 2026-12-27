"""V1.2 daily refresh protocol, public archive replay and failure tests. No network."""
import contextlib
from datetime import date
from io import BytesIO, StringIO
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from urllib.error import HTTPError, URLError

from collector import __main__ as cli
from collector.bulk import BALANCE, BONUS, CAPITAL, FLOW, INCOME, add_schedule
from collector.refresh import Refresh, changes, classify
from collector.universe import DAILY_API, snapshot


def reply(value):
    return BytesIO(json.dumps(value).encode("utf-8"))


def page(code, board):
    return {"pageHelp": {"total": 1, "pageCount": 1, "pageNo": 1,
                         "data": [{"A_STOCK_CODE": code, "STOCK_TYPE": board, "LIST_DATE": "20110110",
                                   "DELIST_DATE": "-", "CSRC_CODE_DESC": "制造业"}]}}


class Daily(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.home = Path(tmp.name)
        self.date = date(2025, 10, 31)
        self.feed = dict(date=20251031, time=160230, total=2, begin=0, end=2,
                         list=[["600001", "主板", 15, 400, "E110", 14.5, 16, 14, 6000],
                               ["688001", "科创板", 10, 0, "P010", 0, 0, 0, 0]])

    def raw(self):
        return [reply(self.feed), reply(page("600001", "1")), reply(page("688001", "8"))]

    def collect(self, folder, *, phase="close", previous=None):
        folder.mkdir()
        client = cli.Downloads(folder, pause=0)
        refresh = Refresh(phase, self.date.isoformat())
        data = snapshot(client, self.date, previous, refresh=refresh, reuse=bool(previous))
        cli.write_json(folder / "manifest.json", dict(files=list(client.index.values()), complete=True))
        return data, refresh

    def run_cli(self, name, source, expected="2025-10-31"):
        output = self.home / name
        args = ["collector", "--output", str(output), "--target-day", expected, "--phase", "close"]
        err = StringIO()
        with patch("sys.argv", args), patch("collector.universe.urlopen", side_effect=source) as fetch, \
                patch("collector.universe.time.sleep"), contextlib.redirect_stderr(err), \
                contextlib.redirect_stdout(StringIO()):
            rc = cli.main()
        self.assertNotEqual(rc, 0)
        self.assertFalse((output / "manifest.json").exists())
        self.assertFalse((output / "batch.json").exists())
        data = (output / "refresh-result.json").read_text(encoding="utf-8")
        self.assertNotIn("private-value", data + err.getvalue())
        return json.loads(data), fetch.call_count

    def test_older_close_and_unfinished_intraday_stop_before_roster(self):
        result, calls = self.run_cli("late", [reply(self.feed)], "2025-11-03")
        self.assertEqual((calls, result["kind"], result["actual_date"]), (1, "stale", "2025-10-31"))
        self.assertEqual(result["sources"][0]["status"], "failed")
        result, calls = self.run_cli("open", [reply(dict(self.feed, time=103000))])
        self.assertEqual((calls, result["kind"], result["actual_date"]), (1, "stale", ""))
        result, _ = self.run_cli("future", [reply(self.feed)], "2025-10-30")
        self.assertEqual(result["kind"], "invalid")

    def test_error_classification_retry_header_and_redaction(self):
        for status, kind in [(401, "auth"), (403, "auth"), (429, "transient"), (503, "transient"), (404, "invalid")]:
            err = HTTPError("https://example.invalid/?key=private-value", status, "private-value",
                            {"Retry-After": "1200"}, None)
            result, calls = self.run_cli(str(status), err)
            self.assertEqual((calls, result["kind"]), (1, kind))
            self.assertEqual(result.get("retry_after_seconds"), 1200 if kind == "transient" else None)
        self.assertEqual(classify(TimeoutError())[0], "transient")
        self.assertEqual(classify(PermissionError())[0], "invalid")
        result, calls = self.run_cli("timeout", URLError("private-value"))
        self.assertEqual((calls, result["kind"]), (3, "transient"))
        result, calls = self.run_cli("html", [BytesIO(b"<HTML>private-value")])
        self.assertEqual((calls, result["kind"]), (1, "invalid"))

    def test_extended_fields_and_replay_complete_same_day_only(self):
        before = self.home / "before"
        with patch("collector.universe.urlopen", side_effect=self.raw()):
            original, _ = self.collect(before)
        today, stocks = original
        quote, halted = (s["quotes"][0] for s in stocks)
        self.assertEqual(quote, dict(date=today, source=DAILY_API, close=15, open=14.5, high=16, low=14,
                                     volume=400, amount=6000))
        self.assertEqual(halted["status"], "suspended")
        self.assertIsNone(halted["close"])
        self.assertNotIn("open", halted)
        with patch("collector.universe.urlopen", side_effect=AssertionError("unexpected request")):
            same, ref = self.collect(self.home / "late", phase="late", previous=before)
            self.assertEqual(same, original)
            self.assertEqual(ref.sources["上交所名录与收盘"]["status"], "reused")
            path = json.loads((before / "manifest.json").read_bytes())["files"][0]["path"]
            (before / path).write_bytes(b"tamper")
            with self.assertRaisesRegex(ValueError, "校验失败"):
                self.collect(self.home / "corrupt", phase="late", previous=before)
        # Incremental history releases can include only new pages.
        cli.write_json(before / "manifest.json", {"complete": True, "files": []})
        with patch("collector.universe.urlopen", side_effect=self.raw()) as fetch:
            fresh, _ = self.collect(self.home / "history", phase="late", previous=before)
            self.assertEqual((fresh, fetch.call_count), (original, 3))

    def test_quote_price_and_unit_guards(self):
        for i, extras in enumerate(([17, 16, 14, 6000], [14.5, 16, 14, 60], [14.5, 16, 14, None])):
            self.feed["list"][0][5:] = extras
            result, _ = self.run_cli(f"invalid-{i}", [reply(self.feed)])
            self.assertEqual(result["kind"], "invalid")
            self.assertIn("600001", result["message"])
        self.feed["list"][0][0] = "private-value"
        result, _ = self.run_cli("untrusted-code", [reply(self.feed)])
        self.assertEqual(result["kind"], "invalid")

    def test_verified_missing_sessions_only(self):
        prior = {"as_of": "2025-10-24"}
        calendar = {"dates": ["2025-10-24", "2025-10-31"], "source": "exchange"}
        path = self.home / "schedule.json"
        for gap in ["2025-10-24", "2025-10-31", "2025-10-26", "2025-11-11", "2025-99-99"]:
            cli.write_json(path, dict(gaps=[gap], source="calendar"))
            with self.assertRaises(ValueError):
                add_schedule(self.home, prior, "2025-10-31", calendar)
        cli.write_json(path, dict(gaps=[]))
        add_schedule(self.home, prior, "2025-10-31", calendar)
        self.assertEqual(calendar["source"], "exchange")
        cli.write_json(path, dict(gaps=["2025-10-30", "2025-10-27", "2025-10-27"], source="calendar"))
        for _ in range(2):
            add_schedule(self.home, prior, "2025-10-31", calendar)
        self.assertEqual(calendar["dates"], ["2025-10-24", "2025-10-27", "2025-10-30", "2025-10-31"])
        self.assertEqual(calendar["source"], "exchange · calendar")

    def test_reject_cross_day_resume_before_requests(self):
        folder = self.home / "old-partial"
        folder.mkdir()
        (folder / "trading-day.txt").write_text("2025-10-30")
        result, calls = self.run_cli("old-partial", AssertionError("unexpected request"))
        self.assertEqual((calls, result["kind"]), (0, "invalid"))

    def test_cli_publish_late_review_and_idempotence(self):
        # Use a complete synthetic roster to exercise the real production size
        # guards, both source modules, raw manifests, and the CLI protocol.
        main = [str(c) for c in (*range(603000, 604000), *range(605000, 605500))]
        star = [str(c) for c in range(688480, 688981)]
        codes = main + star
        rows = [[code, code, 15, 400, "E110", 14.5, 16, 14, 6000] for code in codes]
        rows[-1][3:] = [0, "P010", 0, 0, 0, 0]
        rows[-2][3:] = [0, "E110", 0, 0, 0, 0]
        snapshot = dict(self.feed, total=len(rows), end=len(rows), list=rows)

        def roster(codes, board):
            data = [page(c, board)["pageHelp"]["data"][0] for c in codes]
            return {"pageHelp": {"total": len(data), "pageCount": 1, "pageNo": 1, "data": data}}

        raw = [reply(snapshot), reply(roster(main, "1")), reply(roster(star, "8"))]
        fact = dict(REPORT_DATE="2025-09-30", NOTICE_DATE="2025-10-22", CURRENCY="CNY",
                    PARENT_NETPROFIT=10, TOTAL_PARENT_EQUITY=100)
        capital = dict(END_DATE="2025-10-21", NOTICE_DATE="2025-10-21", TOTAL_SHARES=100,
                       TOTAL_A_SHARES=100, H_FREE_SHARE=0, LIMITED_H_SHARES=0, INFO_CODE=None)
        tables = {key: dict.fromkeys(codes, [fact]) for key in (INCOME, BALANCE, FLOW)}
        tables.update({CAPITAL: dict.fromkeys(codes, [capital]), BONUS: {}})
        versions = []
        for idx, phase in enumerate(["close", "late", "late"]):
            output = self.home / str(idx)
            args = ["collector", "--output", str(output), "--target-day", "2025-10-31", "--phase", phase]
            if idx:
                args += ["--previous", str(self.home / str(idx - 1))]
                tables[INCOME][codes[0]] = [dict(fact, PARENT_NETPROFIT=20)]
            with patch("sys.argv", args), patch("collector.universe.time.sleep"), \
                    patch("collector.universe.urlopen", side_effect=raw if not idx else []), \
                    patch("collector.bulk.fetch_inputs", return_value=tables), \
                    patch("collector.bulk.index_snapshot"), contextlib.redirect_stdout(StringIO()):
                self.assertEqual(cli.main(), 0)
            result = json.loads((output / "refresh-result.json").read_bytes())
            self.assertEqual(result["kind"], "success")
            self.assertEqual(result["counts"], dict(priced=1999, suspended=1, untraded=1, missing=0))
            self.assertEqual(result["changes"]["affected"], [2001, 1, 0][idx])
            manifest = json.loads((output / "manifest.json").read_bytes())
            versions.append(manifest["batch_id"])
            hashes = {item["path"]: item["sha256"] for item in manifest["files"]}
            self.assertEqual(hashes["disclosure-changes.json"], cli.digest((output / "disclosure-changes.json").read_bytes()))
        self.assertNotEqual(versions[0], versions[1])
        self.assertEqual(versions[1], versions[2])
        latest = json.loads((output / "batch.json").read_bytes())["securities"][0]
        self.assertEqual([(r["pub"], r["profit"]) for r in latest["filings"]],
                         [("2025-10-22", 10), ("2025-10-31", 20)])

    def test_changes_include_only_newly_observed_versions(self):
        fact = dict(period="2025-09-30", pub="2025-10-20")
        event = dict(id="distribution", pub="2025-10-01")
        old = dict(code="600001", filings=[fact], dividends=[event])
        revised = dict(old, filings=[fact, dict(fact, pub="2025-10-29")],
                       dividends=[event, dict(event, pub="2025-10-30", cancelled=True)])
        new = dict(code="600002", shares=[dict(date="2025-10-30", pub="2025-10-30")])
        result, codes = changes(dict(securities=[old]), [revised, new])
        self.assertEqual(result, dict(added=1, updated=1, cancelled=1, affected=2))
        self.assertEqual(codes, ["600001", "600002"])
        self.assertEqual(changes(dict(securities=[revised, new]), [revised, new])[0]["affected"], 0)


if __name__ == "__main__":
    unittest.main()
