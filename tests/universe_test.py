from datetime import date, datetime, timedelta
import hashlib
from io import BytesIO
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from collector.__main__ import Downloads
from collector.universe import CLOSE_API, SHANGHAI, snapshot


def stock(code, board="1", listed="20200630"):
    return dict(A_STOCK_CODE=code, STOCK_TYPE=board, SEC_NAME_CN="旧简称",
                LIST_DATE=listed, DELIST_DATE="-", CSRC_CODE_DESC="制造业")


def page(rows, number=1, total=None, pages=1):
    return dict(pageHelp=dict(total=len(rows) if total is None else total, pageNo=number,
                              pageCount=pages, data=rows))


class Universe(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.client = Downloads(Path(tmp.name), pause=0)
        self.end = date(2025, 11, 1)
        self.quotes = dict(date=20251031, time=160400, total=4, begin=0, end=4,
                           list=[["600000", "新简称", 12.34, 15800, "E110    "],
                                 ["688001", "科创", 20, 0, "P010    "],
                                 ["689009", "存托凭证", 50, 30000, "E110    "],
                                 ["900901", "B股", .83, 100, "E110    "]])
        self.main = page([stock("600000"), stock("601888", listed="20251103")])
        self.star = page([stock("688001", "8"), stock("689009", "8")])

    def run_snapshot(self, docs=None, previous=None):
        docs = docs or [self.quotes, self.main, self.star]
        responses = [v if isinstance(v, Exception) else BytesIO(json.dumps(v).encode()) for v in docs]
        with patch("collector.universe.urlopen", side_effect=responses), patch("collector.universe.time.sleep"):
            return snapshot(self.client, self.end, previous)

    def test_scope_pagination_raw_archives_and_suspension(self):
        first, second = self.main["pageHelp"]["data"]
        day, rows = self.run_snapshot([self.quotes, page([first], 1, 2, 2), page([second], 2, 2, 2),
                                       self.star])
        self.assertEqual(day, "2025-10-31")
        self.assertEqual([r["code"] for r in rows], ["600000", "688001"])
        self.assertEqual(rows[0]["listed"], "2020-06-30")
        self.assertEqual(rows[0]["name"], "新简称")
        self.assertEqual(rows[0]["quotes"], [dict(date=day, close=12.34, source=CLOSE_API)])
        self.assertEqual(rows[1]["quotes"][0]["status"], "suspended")
        self.assertIsNone(rows[1]["quotes"][0]["close"])
        self.assertEqual(len(self.client.index), 4)
        for entry in self.client.index.values():
            raw = (self.client.folder / entry["path"]).read_bytes()
            self.assertEqual(hashlib.sha256(raw).hexdigest(), entry["sha256"])

    def test_closing_feed_checks(self):
        for change in [dict(total=5), dict(end=3), dict(time=144459), dict(date=20251103),
                       dict(list=self.quotes["list"][:-1])]:
            with self.assertRaises(ValueError):
                self.run_snapshot([dict(self.quotes, **change)])
        for value in [["600000", "重复", 33, 10, "E110"], ["688001", "交易中", 3, 100, "T110"],
                      ["688001", "无效", -1, 100, "E110"]]:
            self.quotes["list"][1] = value
            with self.assertRaises(ValueError):
                self.run_snapshot([self.quotes])

    def test_reject_partial_or_inconsistent_roster(self):
        for main in [page([stock("600000")], total=2), page([stock("600000"), stock("600000")]),
                     page([stock("600000"), stock("601888")]), page([stock("600000")], number=2)]:
            self.client.index.clear()
            with self.assertRaises(ValueError):
                self.run_snapshot([self.quotes, main, self.star])
        self.client.index.clear()
        self.quotes["list"][-1][0] = "603001"
        with self.assertRaises(ValueError):
            self.run_snapshot()

    def test_same_day_checkpoint_never_reuses_quotes(self):
        self.run_snapshot()
        self.client = Downloads(self.client.folder, pause=0)
        self.quotes["list"][0][2] = 17
        _, rows = self.run_snapshot([self.quotes])
        self.assertEqual(rows[0]["quotes"][0]["close"], 17)

    def test_fallback_requires_fresh_verified_originals(self):
        self.run_snapshot()
        previous = self.client.folder
        records = list(self.client.index.values())
        manifest = previous / "manifest.json"

        def replay(age, dest):
            for entry in records:
                entry["fetched_at"] = (datetime.now(SHANGHAI) - timedelta(days=age)).isoformat()
            manifest.write_text(json.dumps(dict(complete=True, files=records)), encoding="utf-8")
            self.client = Downloads(previous / dest, pause=0)
            self.client.folder.mkdir()
            return self.run_snapshot([self.quotes] + [TimeoutError()] * 4, previous)

        self.quotes["list"][0][1] = "最新简称"
        _, rows = replay(2, "fresh")
        self.assertEqual(rows[0]["name"], "最新简称")
        with self.assertRaises(TimeoutError):
            replay(6, "expired")
        (previous / records[1]["path"]).write_bytes(b"{}")
        with self.assertRaisesRegex(ValueError, "校验失败"):
            replay(1, "corrupt")


if __name__ == "__main__":
    unittest.main()
