"""Current Shanghai A-share universe and official end-of-day quotes."""
from datetime import datetime, timedelta, timezone
import hashlib
import json
import math
import re
import sys
import time
from urllib.parse import urlencode
from urllib.error import HTTPError
from urllib.request import Request, urlopen
from .refresh import InvalidSource, StaleClose

LIST_PAGE = "https://www.sse.com.cn/assortment/stock/list/share/"
LIST_API = "https://query.sse.com.cn/sseQuery/commonQuery.do?"
EVENT_API = "https://query.sse.com.cn/sseQuery/commonSoaQuery.do?"
CLOSE_API = ("https://yunhq.sse.com.cn:32042/v1/sh1/list/exchange/equity"
             "?select=code,name,close,volume,tradephase&begin=0&end=10000")
# Retain the original endpoint identity for existing V1.1 archive replay.
DAILY_API = CLOSE_API.replace("tradephase&", "tradephase,open,high,low,amount&")
BOARD = {"1": r"60[0-9]{4}", "8": r"688[0-9]{3}"}
SHANGHAI = timezone(timedelta(hours=8))


def _record(client, key, item):
    client.index[key] = item
    # Persist even when the next board fails before the financial data starts.
    if hasattr(client, "checkpoint"):
        tmp = client.checkpoint.with_suffix(".part")
        tmp.write_text(json.dumps(client.index, ensure_ascii=False), encoding="utf-8")
        tmp.replace(client.checkpoint)


def _reuse_roster(client, previous, url, key, dest):
    """Use a checked raw page on transport errors only, retaining its original timestamp."""
    manifest = json.loads((previous / "manifest.json").read_bytes())
    if manifest.get("complete") is not True:
        return None
    for item in manifest["files"]:
        if item.get("url") != url or item.get("path") != dest.name:
            continue
        fetched = datetime.fromisoformat(item["fetched_at"]).astimezone(SHANGHAI)
        if not timedelta() <= datetime.now(SHANGHAI) - fetched <= timedelta(days=5):
            return None
        raw = (previous / dest.name).read_bytes()
        if hashlib.sha256(raw).hexdigest() != item["sha256"]:
            raise ValueError("前次上交所名录原件校验失败")
        dest.write_bytes(raw)
        _record(client, key, item)
        print(f"名录下载暂时失败，复用 {fetched.date()} 的上交所名录原件，须与本次行情逐股核对。",
              file=sys.stderr)
        return json.loads(raw)
    return None


def _fetch(client, url, previous=None):
    # Roster and optional event checkpoints are valid only on their retrieval
    # day. Never reuse prices even if requested by a caller.
    key = hashlib.sha256(url.encode()).hexdigest()
    path = client.folder / ("sse-" + key[:20] + ".json")
    cached = client.index.get(key, {})
    if (url.startswith((LIST_API, EVENT_API)) and cached.get("url") == url and path.is_file()
            and cached.get("path") == path.name
            and cached.get("fetched_at", "")[:10] == datetime.now(SHANGHAI).date().isoformat()):
        raw = path.read_bytes()
        if hashlib.sha256(raw).hexdigest() == cached.get("sha256"):
            return json.loads(raw)
    for attempt in range(3):
        time.sleep(client.pause if not attempt else 2 ** attempt)
        try:
            req = Request(url, headers={"User-Agent": "CompoundScale/1.0", "Referer": LIST_PAGE})
            with urlopen(req, timeout=15) as response:
                raw = response.read(12_000_001)
            if len(raw) > 12_000_000:
                raise ValueError("上交所响应超过容量限制")
            obj = json.loads(raw)
            if not isinstance(obj, dict):
                raise ValueError("上交所数据格式异常")
            break
        except HTTPError:
            # The scheduler, not the page reader, honours Retry-After.
            raise
        except OSError:
            if attempt == 1 and previous and url.startswith(LIST_API):
                obj = _reuse_roster(client, previous, url, key, path)
                if obj is not None:
                    return obj
            if attempt == 2:
                raise
    path.write_bytes(raw)
    now = datetime.now(SHANGHAI).isoformat(timespec="seconds")
    _record(client, key, dict(path=path.name, url=url, sha256=hashlib.sha256(raw).hexdigest(),
                              fetched_at=now))
    return obj


def _roster(fetch, board):
    params = dict(sqlId="COMMON_SSE_CP_GPJCTPZ_GPLB_GP_L", STOCK_TYPE=board,
                  COMPANY_STATUS="2,4,5,7,8", type="inParams", CSRC_CODE="", PROVINCE="",
                  COMPANY_CODE="", isPagination="true")
    total, pages, rows = None, None, []
    for page in range(1, 101):
        params.update({"pageHelp.pageSize": 3000, "pageHelp.pageNo": page,
                       "pageHelp.beginPage": page, "pageHelp.endPage": page, "pageHelp.cacheSize": 1})
        doc = fetch(LIST_API + urlencode(params))
        p = doc["pageHelp"]
        if page == 1:
            total, pages = p["total"], p["pageCount"]
        if (doc.get("actionErrors") or doc.get("fieldErrors") or p["pageNo"] != page
                or total != p["total"] or pages != p["pageCount"] or not p["data"]):
            raise InvalidSource(f"上交所股票名单第 {page} 页不一致")
        rows.extend(p["data"])
        if page == pages:
            if len(rows) != total:
                raise InvalidSource("上交所股票名单不完整")
            return rows
    raise ValueError("上交所股票名单分页异常")


def _day(stamp):
    if not re.fullmatch(r"[0-9]{8}", str(stamp)):
        raise ValueError("上交所日期无效")
    return datetime.strptime(str(stamp), "%Y%m%d").date()


def _closes(doc, end, *, extended=False):
    stamp = _day(doc["date"])
    if stamp > end or stamp.isoweekday() > 5 or not re.fullmatch(
            r"(?:1[5-9]|2[0-3])[0-5][0-9][0-5][0-9]", str(doc["time"])):
        raise ValueError("上交所尚无指定截止日内的有效收盘快照")
    if doc["begin"] != 0 or doc["end"] != doc["total"] or len(doc["list"]) != doc["total"]:
        raise InvalidSource("上交所收盘快照不完整")
    result = {}
    for values in doc["list"]:
        if len(values) != (9 if extended else 5):
            raise InvalidSource("上交所收盘列数异常")
        code, name, close, volume, phase = values[:5]
        # The exchange feed also carries B shares and STAR depositary receipts.
        if not any(re.fullmatch(pattern, code) for pattern in BOARD.values()):
            continue
        if isinstance(phase, str) and phase[2:3] == "0":
            continue  # Not yet listed. The roster consistency check still applies.
        if code in result:
            raise InvalidSource(f"{code} 收盘快照重复")
        if not isinstance(name, str) or not name.strip():
            raise InvalidSource(f"{code} 缺少当日证券简称")
        # TradingPhaseCode first character: E = closed, P = suspended.
        # During suspensions a feed may carry forward yesterday's close.
        if not isinstance(phase, str) or not phase.startswith(("E", "P")) or phase[2:3] != "1":
            raise InvalidSource(f"{code} 非收盘或非在市状态")
        if type(volume) not in (float, int) or not math.isfinite(volume) or volume < 0:
            raise InvalidSource(f"{code} 成交量异常")
        row = dict(date=stamp.isoformat(), close=None, source=DAILY_API if extended else CLOSE_API)
        if phase.startswith("P"):
            row["status"] = "suspended"
        elif volume == 0:
            row["status"] = "untraded"
        elif type(close) not in (float, int) or not math.isfinite(close) or not 0 < close < 1_000_000:
            raise InvalidSource(f"{code} 收盘价异常")
        else:
            row["close"] = close
            if extended:
                opening, high, low, amount = values[5:]
                if (any(type(v) not in (float, int) or not math.isfinite(v) for v in values[5:])
                        or not 0 < low <= opening <= high < 1_000_000 or not low <= close <= high
                        or int(volume) != volume or amount <= 0):
                    raise InvalidSource(f"{code} 日线价格、成交量或成交额异常")
                # SSE feed reports shares and CNY. The amount is rounded to
                # whole yuan. Reject crossed units instead of guessing a factor.
                if not low * volume - 1 <= amount <= high * volume + 1:
                    raise InvalidSource(f"{code} 成交均价超出日内区间")
                row.update(open=opening, high=high, low=low, volume=int(volume), amount=amount)
        result[code] = (name.strip(), row)
    if not any(row["close"] is not None for _, row in result.values()):
        raise ValueError("上交所未返回有效 A 股收盘价")
    return stamp, result


def _parse_snapshot(fetch, url, end, refresh=None):
    doc = fetch(url)
    if refresh and refresh.target_day:
        stamp = _day(doc["date"])
        if re.fullmatch(r"(?:0[0-9]|1[0-4])[0-5][0-9][0-5][0-9]", str(doc["time"])):
            # An intraday quote has no official closing date yet.
            raise StaleClose()
        refresh.check_date(stamp.isoformat())
    stamp, closes = _closes(doc, end, extended=url == DAILY_API)
    if refresh:
        refresh.check_date(stamp.isoformat())
    stocks = {}
    for board, pattern in BOARD.items():
        before = len(stocks)
        for row in _roster(fetch, board):
            code = row["A_STOCK_CODE"]
            if row["STOCK_TYPE"] != board:
                raise ValueError("上交所板块信息不一致")
            if board == "8" and re.fullmatch(r"689[0-9]{3}", code):
                continue  # STAR CDRs share the listing endpoint with A shares.
            if not re.fullmatch(pattern, code) or code in stocks:
                raise ValueError(f"{code} 证券代码异常或重复")
            listed = _day(row["LIST_DATE"])
            delisted = row["DELIST_DATE"]
            if listed > stamp or (delisted not in (None, "", "-") and _day(delisted) <= stamp):
                continue
            if code not in closes:
                raise InvalidSource(f"{code} 缺少收盘快照")
            name, quote = closes[code]
            stocks[code] = dict(code=code, name=name, listed=listed.isoformat(),
                                industry=row.get("CSRC_CODE_DESC") or "", quotes=[quote])
        if len(stocks) == before:
            raise ValueError("上交所板块股票名单为空")
    if stocks.keys() != closes.keys():
        raise InvalidSource(f"{min(closes.keys() - stocks.keys())} 收盘快照未在股票名单中确认")
    return stamp.isoformat(), [stocks[code] for code in sorted(stocks)]


class _MissingPage(Exception):
    pass


def _replay(client, previous, end, refresh):
    """Revalidate an entire close + board set or fetch all of it afresh."""
    manifest = json.loads((previous / "manifest.json").read_bytes())
    pages = {f["url"]: f for f in manifest["files"] if f.get("url")}
    used = []

    def fetch(url):
        # Incremental history batches may legitimately omit prior SSE pages.
        entry = pages.get(url)
        if not entry:
            raise _MissingPage()
        path = previous / entry["path"]
        if path.resolve().parent != previous.resolve() or path.name != entry["path"]:
            raise ValueError("快照原件路径异常")
        raw = path.read_bytes()
        if hashlib.sha256(raw).hexdigest() != entry["sha256"]:
            raise InvalidSource("前次收盘或名录原件校验失败")
        used.append((entry, raw))
        return json.loads(raw)

    url = DAILY_API if DAILY_API in pages else CLOSE_API
    result = _parse_snapshot(fetch, url, end, refresh)
    for entry, raw in used:
        key = hashlib.sha256(entry["url"].encode()).hexdigest()
        path = client.folder / ("sse-" + key[:20] + ".json")
        path.write_bytes(raw)
        _record(client, key, dict(entry, path=path.name))
    return result


def snapshot(client, end, previous=None, *, refresh=None, reuse=False):
    """Return only a current roster matched bidirectionally to its closing feed."""
    if (reuse and previous and refresh and refresh.target_day
            and (refresh.phase == "late" or (refresh.phase == "manual"
                 and end < datetime.now(SHANGHAI).date()))):
        try:
            result = _replay(client, previous, end, refresh)
            refresh.source("上交所名录与收盘", "reused", len(result[1]), "复用同一交易日已核验原件")
            return result
        except _MissingPage:
            refresh.actual_date = ""

    def fetch(url):
        return _fetch(client, url, previous)

    return _parse_snapshot(fetch, DAILY_API if refresh else CLOSE_API, end, refresh)
