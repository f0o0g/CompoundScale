"""Throttled public SSE history. One immutable raw response per symbol/window."""
from concurrent.futures import ThreadPoolExecutor
from datetime import date, datetime
import json
import math
import re
from threading import Lock
import time
from urllib.request import Request, urlopen

from .__main__ import SHANGHAI, digest, write_json

URL = "https://yunhq.sse.com.cn:32042/v1/sh1/dayk/{}?select=date,close,volume&begin=-{}&end=-1"


def parse_prices(doc, code):
    if (doc.get("code") != code or doc["end"] != doc["total"] or doc["begin"] < 0
            or doc["end"] - doc["begin"] != len(doc["kline"]) or not doc["kline"]):
        raise ValueError("日线不完整")
    prev = ""
    result = {}
    for stamp, price, volume in doc["kline"]:
        t = str(stamp)
        if len(t) != 8 or not t.isdigit():
            raise ValueError("行情日期错误")
        dt = date.fromisoformat(t[:4] + "-" + t[4:6] + "-" + t[6:]).isoformat()
        if dt <= prev or type(volume) not in (int, float) or not math.isfinite(volume) or volume < 0:
            raise ValueError("日线顺序、重复或成交量异常")
        prev = dt
        if not volume:
            result[dt] = dict(date=dt, close=None, status="untraded")
        elif type(price) in (int, float) and 0 < price < 1_000_000:
            result[dt] = dict(date=dt, close=price)
        else:
            raise ValueError("无有效收盘价")
    return result


class PriceArchive:
    def __init__(self, folder, asof, pause=.28):
        self.folder, self.asof = folder, asof
        self.path = folder / "prices"
        self.path.mkdir(parents=True, exist_ok=True)
        self.lock = Lock()
        self.pause, self.next_time = pause, 0
        self.requests = 0

    def throttle(self):
        with self.lock:
            time.sleep(max(0, self.next_time - time.monotonic()))
            self.next_time = time.monotonic() + self.pause
            self.requests += 1

    def get(self, code, start, offline=False):
        if not re.fullmatch(r"(?:600|601|603|605|688)\d{3}", code):
            raise ValueError("沪市 A 股代码无效")
        return self._window(code, start, offline)

    def calendar(self, start, offline=False):
        # Independent benchmark sessions. Never infer a complete exchange
        # calendar from the union of the selected companies' quotes.
        return self._window("000001", start, offline)

    def _window(self, code, start, offline):
        # The endpoint counts backward from the live session, not our release.
        span = (max(datetime.now(SHANGHAI).date(), date.fromisoformat(self.asof))
                - date.fromisoformat(start)).days + 5
        n = next((size for size in (380, 1900, 5000, 10000, 20000, 40000) if size >= span), None)
        if n is None:
            raise ValueError("请求区间过长")
        for meta in sorted(self.path.glob(code + "-*.meta")):
            item = json.loads(meta.read_bytes())
            if item["as_of"] != self.asof or item["start"] > start:
                continue
            dest = meta.with_suffix(".json")
            if item["path"] != "prices/" + dest.name:
                raise ValueError("行情原件路径异常")
            raw = dest.read_bytes()
            if digest(raw) != item["sha256"]:
                raise ValueError("历史行情原件损坏")
            return item, parse_prices(json.loads(raw), code)
        if offline:
            raise ValueError("无可复用行情原件")
        url = URL.format(code, n)
        for attempt in range(3):
            self.throttle()
            try:
                req = Request(url, headers={"Referer":"https://www.sse.com.cn/", "User-Agent":"CompoundScale/1.1"})
                with urlopen(req, timeout=10) as response:
                    raw = response.read(4_000_001)
                if len(raw)>4_000_000:
                    raise ValueError("日线原件过大")
                doc = json.loads(raw)
                quotes = parse_prices(doc, code)
                if doc["begin"] and min(quotes)>start:
                    raise ValueError("请求区间被截断")
                break
            except (OSError, ValueError, TypeError, KeyError):
                if attempt == 2:
                    raise
                time.sleep(2 ** (attempt+1))
        dest = self.path / f"{code}-{self.asof}-{n}.json"
        item = dict(url=url, sha256=digest(raw), path="prices/"+dest.name,
                    fetched_at=datetime.now(SHANGHAI).isoformat(timespec="seconds"),
                    start=start, as_of=self.asof)
        dest.write_bytes(raw)
        write_json(dest.with_suffix(".meta"), item)
        return item, quotes

    def run(self, tasks, report, paused=lambda: False, offline=False):
        # Bound outstanding requests. Stop scheduling as soon as pause is observed.
        def work(task):
            code, start = task
            if paused():
                return None
            try:
                item, quotes = self.get(code, start, offline)
                return code, item, quotes, ""
            except (KeyError, TypeError, OSError, ValueError) as exc:
                reason = str(exc) if isinstance(exc, ValueError) else type(exc).__name__
                return code, None, {}, reason[:90]
        with ThreadPoolExecutor(max_workers=3) as workers:
            for i in range(0, len(tasks), 12):
                if paused():
                    return
                for result in workers.map(work, tasks[i:i+12]):
                    if result is not None:
                        report(*result)
