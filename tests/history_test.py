"""Offline checks of history inputs, replay and merge guards."""
import io
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from collector import history
from collector.__main__ import write_json
from collector.history_audit import _benchmark, _verify_quotes
from collector.history_events import (DELIST_QUERY, SUSPENSION_QUERY, apply_suspensions,
                                      delistings, suspension_url, suspensions)
from collector.history_prices import parse_prices, PriceArchive


def prices(code="600010"):
    return dict(code=code, begin=0, end=3, total=3,
                kline=[[20251029, 8, 450], [20251030, 12, 0], [20251031, 10, 150]])


def exchange_page(query, *rows):
    return dict(sqlId=query, pageHelp=dict(pageNo=1, pageCount=1, total=len(rows), data=rows))


class History(unittest.TestCase):
    def test_candidate_audit_detects_missing_price_and_unconfirmed_halt(self):
        doc = dict(code="000001", begin=0, end=3, total=3,
                   kline=[[20251029, 100], [20251030, 101], [20251031, 102]])
        days = _benchmark(doc, "2025-10-29", "2025-10-31")
        raw = parse_prices(prices(), "600010")
        stock = dict(code="600010", listed=days[0], quotes=list(raw.values()))
        self.assertEqual(_verify_quotes(stock, raw, days, set(), days[0])["priced"], 2)
        stock["quotes"][1] = dict(date=days[1], close=None, status="suspended")
        with self.assertRaisesRegex(ValueError, "日线原件"):
            _verify_quotes(stock, raw, days, set(), days[0])
        self.assertEqual(_verify_quotes(stock, raw, days, {days[1]}, days[0])["suspended"], 1)
        stock["quotes"].pop(1)
        with self.assertRaisesRegex(ValueError, "交易日缺漏"):
            _verify_quotes(stock, raw, days, {days[1]}, days[0])
        doc["kline"].pop(1)
        with self.assertRaisesRegex(ValueError, "原件不完整"):
            _benchmark(doc, days[0], days[-1])

    def test_retired_issuer_and_b_share_are_distinct(self):
        row = dict(A_STOCK_CODE="600010", STOCK_TYPE="1", STATE_CODE="3",
                   LIST_DATE="20100329", DELIST_DATE="20251030", COMPANY_ABBR="测试")
        doc = exchange_page(DELIST_QUERY, row, dict(row, STOCK_TYPE="2"))
        stocks = delistings(doc, "2025-01-01", "2025-12-31")
        self.assertEqual(list(stocks), ["600010"])
        self.assertEqual(stocks["600010"]["delisted"], "2025-10-30")
        self.assertFalse(delistings(doc, "2025-10-30", "2025-12-31"))
        self.assertFalse(delistings(doc, "2025-01-01", "2025-10-29"))
        with self.assertRaisesRegex(ValueError, "身份冲突"):
            delistings(exchange_page(DELIST_QUERY, row, row), "2025-01-01", "2025-12-31")
        doc["pageHelp"]["pageCount"] = 2
        with self.assertRaisesRegex(ValueError, "分页不完整"):
            delistings(doc, "2025-01-01", "2025-12-31")

    def test_halt_dates_exclude_partial_sessions_and_non_trading_days(self):
        row = dict(productCode="600010", controlType="TR", type="LXTP", stopTime="",
                   startStopDate="20241230", endStopDate="20250103")
        sessions = ["2024-12-31", "2025-01-02", "2025-01-03", "2025-01-06"]
        temporary = dict(row, type="LSTP", stopTime="PM", startStopDate="20250106", endStopDate="20250106")
        doc = exchange_page(SUSPENSION_QUERY, row, temporary, dict(row, productCode="113056"))
        self.assertEqual(suspensions(doc, 2025, sessions), {"600010": {"2025-01-02", "2025-01-03"}})
        query = exchange_page(SUSPENSION_QUERY, dict(temporary, stopTime="WH"))
        self.assertEqual(suspensions(query, 2025, sessions), {"600010": {"2025-01-06"}})
        open_notice = exchange_page(SUSPENSION_QUERY, dict(row, endStopDate=""))
        self.assertEqual(suspensions(open_notice, 2025, sessions)["600010"], set(sessions[1:]))
        with self.assertRaisesRegex(ValueError, "冲突"):
            apply_suspensions({"2025-01-02": {"close": 1}}, {"2025-01-02": "sse"},
                              "2025-01-01", "2025-01-06")

    def test_exchange_confirmed_halt_reused_when_resuming(self):
        request = dict(start="2025-10-29", end="2025-10-31", as_of="2025-10-31",
                       tasks={"600010": "2020-01-01"})
        benchmark = prices("000001")
        benchmark["kline"][1][2] = 10
        daily = prices()
        daily["kline"].pop(1)
        daily.update(end=2, total=2)
        halt = dict(productCode="600010", controlType="TR", type="LSTP", stopTime="WH",
                    startStopDate="20251030", endStopDate="20251030")
        page = exchange_page(SUSPENSION_QUERY, halt)
        with TemporaryDirectory() as tmp, patch("collector.history_prices.urlopen") as fetch, \
                patch("collector.universe.urlopen") as events, patch("collector.universe.time.sleep"), \
                patch("collector.history._tables", return_value=({}, [])):
            folder = Path(tmp)
            fetch.side_effect = lambda req, **kw: io.BytesIO(json.dumps(
                benchmark if "/000001?" in req.full_url else daily).encode())
            events.return_value = io.BytesIO(json.dumps(page).encode())
            history.download(folder, request)
            history.download(folder, request)
            events.assert_called_once()
            self.assertEqual(fetch.call_count, 2)
            entry = json.loads((folder / "group-0.json").read_bytes())["entries"]["600010"]
            self.assertEqual(entry["quotes"][1], dict(date="2025-10-30", close=None,
                                                     status="suspended", source=suspension_url(2025)))

    def test_unexplained_gaps_respect_identity_and_end_of_listing(self):
        stock = dict(code="600010", listed="2025-10-28", delisted="2025-10-31",
                     quotes=[dict(date="2025-10-28", close=None, status="suspended")])
        rosters = {"2025-10-30": dict(members={"600011": "2020-01-01"})}
        sessions = [f"2025-10-{d}" for d in range(27, 32)]
        self.assertEqual(history._remaining_gaps(stock, sessions, rosters), ["2025-10-29"])

    def test_progress_update_retries_windows_file_contention(self):
        with TemporaryDirectory() as tmp, patch("collector.__main__.time.sleep") as wait:
            target = Path(tmp) / "history-status.json"
            write_json(target, {"done": 1})
            busy = PermissionError("sharing violation")
            busy.winerror = 32
            replace = Path.replace
            attempts = []

            def busy_once(source, dest):
                attempts.append(source)
                if len(attempts) == 1:
                    raise busy
                self.assertEqual(json.loads(dest.read_bytes()), {"done": 1})
                return replace(source, dest)

            with patch.object(Path, "replace", busy_once):
                write_json(target, {"done": 2})
            wait.assert_called_once()
            self.assertEqual(json.loads(target.read_bytes()), {"done": 2})
            with patch.object(Path, "replace", side_effect=busy) as denied:
                with self.assertRaises(PermissionError):
                    write_json(target, {"done": 3})
                self.assertEqual(denied.call_count, 8)
            self.assertEqual(json.loads(target.read_bytes()), {"done": 2})

    def test_quote_validation(self):
        data = prices()
        parsed = parse_prices(data, "600010")
        self.assertEqual(parsed["2025-10-30"]["status"], "untraded")
        self.assertIsNone(parsed["2025-10-30"]["close"])
        for invalid in (dict(data, code="600020"), dict(data, total=4),
                        dict(data, kline=list(reversed(data["kline"]))),
                        dict(data, kline=[data["kline"][0]] * 3)):
            with self.assertRaises(ValueError):
                parse_prices(invalid, "600010")

    def test_resumed_download_checks_original_bytes(self):
        with TemporaryDirectory() as folder, patch("collector.history_prices.urlopen") as fetch:
            fetch.return_value = io.BytesIO(json.dumps(prices()).encode())
            archive = PriceArchive(Path(folder), "2025-10-31", pause=0)
            item, rows = archive.get("600010", "2025-10-29")
            self.assertEqual(archive.get("600010", "2025-10-30", offline=True), (item, rows))
            (Path(folder) / item["path"]).write_bytes(b"{}")
            with self.assertRaisesRegex(ValueError, "损坏"):
                archive.get("600010", "2025-10-29", offline=True)
            fetch.assert_called_once()

    def test_partial_raw_and_newer_daily_writes(self):
        request = dict(start="2025-10-29", end="2025-10-31", as_of="2025-10-31", tasks={"600010":"2020-01-01"})
        stock = dict(code="600010", listed="2020-01-01", quotes=[
            dict(date="2025-10-30", close=None, status="suspended"),
            dict(date="2025-10-31", close=99), dict(date="2025-11-03", close=102)])
        batch = dict(universe="sse_a", as_of="2025-11-03", securities=[stock],
                     calendar=dict(source="older", dates=["2025-11-03"]))
        with TemporaryDirectory() as tmp, patch("collector.history_prices.urlopen") as fetch, \
                patch("collector.history._tables", return_value=({}, [])):
            folder = Path(tmp)
            benchmark = prices("000001")
            benchmark["kline"][1][2] = 300
            fetch.side_effect = lambda req, **kw: io.BytesIO(json.dumps(
                benchmark if "/000001?" in req.full_url else prices()).encode())
            history.download(folder, request)
            write_json(folder / "base.json", batch)
            history.merge(folder, request)
            after = json.loads((folder / "batch.json").read_bytes())
            self.assertEqual([q["close"] for q in after["securities"][0]["quotes"]], [8, None, 99, 102])
            self.assertEqual(after["calendar"]["dates"], ["2025-10-29","2025-10-30","2025-10-31","2025-11-03"])
            (folder / "group-0.json").write_bytes(b"{}")
            with self.assertRaisesRegex(ValueError, "校验失败"):
                history.merge(folder, request)
            self.assertEqual(fetch.call_count, 2)

    def test_prices_respect_roster_and_listing_identity(self):
        stock = dict(code="600010", listed="2020-01-01", quotes=[])
        batch = dict(as_of="2025-11-03", rosters={"2025-10-29":dict(members={"600010":"2021-04-05"}),
                                                "2025-10-30":dict(members={"600011":"2020-01-01"})})
        entry = dict(source="source", quotes=list(parse_prices(prices(), "600010").values()))
        history._prices(batch, stock, entry, dict(start="2025-10-29", end="2025-10-31"))
        self.assertEqual([q["date"] for q in stock["quotes"]], ["2025-10-31"])

    def test_replay_never_overrides_current_release(self):
        old = dict(period="2025-12-31", pub="2026-04-29", profit=120)
        early = dict(old, pub="2026-04-10", profit=100)
        self.assertEqual(history._fill([old], [early, dict(old, profit=90)], "period"), [early, old])

    def test_older_download_does_not_reverse_a_daily_dividend_correction(self):
        daily = dict(REPORT_DATE="2024-12-31", NOTICE_DATE="2025-06-01",
                     EX_DIVIDEND_DATE="2025-06-18", ASSIGN_PROGRESS="实施分配", PRETAX_BONUS_RMB=2)
        existing = history.distributions("600010", [daily], [], [], "2024-01-01", "2025-11-03")
        stock = dict(code="600010", dividends=existing, dps_until="2025-11-03")
        stale = dict(daily, EX_DIVIDEND_DATE="2025-06-16", PRETAX_BONUS_RMB=1)
        earlier = dict(daily, REPORT_DATE="2023-12-31", NOTICE_DATE="2024-06-01",
                       EX_DIVIDEND_DATE="2024-06-18")
        tables = {history.BONUS: {"600010": [stale, earlier]}}
        history._statements(stock, tables, 2023, "2025-10-31")
        self.assertEqual(len(stock["dividends"]), 2)
        self.assertIn(existing[0], stock["dividends"])
        self.assertEqual(stock["dps_until"], "2025-11-03")
