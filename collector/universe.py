"""Current Shanghai A-share universe and official end-of-day quotes."""
from datetime import datetime, timedelta, timezone
import hashlib
import json
import math
import re
import sys
import time
from urllib.parse import urlencode
from urllib.request import Request, urlopen

LIST_PAGE = "https://www.sse.com.cn/assortment/stock/list/share/"
LIST_API = "https://query.sse.com.cn/sseQuery/commonQuery.do?"
EVENT_API = "https://query.sse.com.cn/sseQuery/commonSoaQuery.do?"
CLOSE_API = ("https://yunhq.sse.com.cn:32042/v1/sh1/list/exchange/equity"
             "?select=code,name,close,volume,tradephase&begin=0&end=10000")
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
        except (OSError, ValueError) as exc:
            if attempt == 1 and isinstance(exc, OSError) and previous and url.startswith(LIST_API):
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


def _roster(client, board, previous):
    params = dict(sqlId="COMMON_SSE_CP_GPJCTPZ_GPLB_GP_L", STOCK_TYPE=board,
                  COMPANY_STATUS="2,4,5,7,8", type="inParams", CSRC_CODE="", PROVINCE="",
                  COMPANY_CODE="", isPagination="true")
    total, pages, rows = None, None, []
    for page in range(1, 101):
        params.update({"pageHelp.pageSize": 3000, "pageHelp.pageNo": page,
                       "pageHelp.beginPage": page, "pageHelp.endPage": page, "pageHelp.cacheSize": 1})
        doc = _fetch(client, LIST_API + urlencode(params), previous)
        p = doc["pageHelp"]
        if page == 1:
            total, pages = p["total"], p["pageCount"]
        if (doc.get("actionErrors") or doc.get("fieldErrors") or p["pageNo"] != page
                or total != p["total"] or pages != p["pageCount"] or not p["data"]):
            raise ValueError("上交所股票名单分页不一致")
        rows.extend(p["data"])
        if page == pages:
            if len(rows) != total:
                raise ValueError("上交所股票名单不完整")
            return rows
    raise ValueError("上交所股票名单分页异常")


def _day(stamp):
    if not re.fullmatch(r"[0-9]{8}", str(stamp)):
        raise ValueError("上交所日期无效")
    return datetime.strptime(str(stamp), "%Y%m%d").date()


def _closes(doc, end):
    stamp = _day(doc["date"])
    if stamp > end or stamp.isoweekday() > 5 or not re.fullmatch(
            r"(?:1[5-9]|2[0-3])[0-5][0-9][0-5][0-9]", str(doc["time"])):
        raise ValueError("上交所尚无指定截止日内的有效收盘快照")
    if doc["begin"] != 0 or doc["end"] != doc["total"] or len(doc["list"]) != doc["total"]:
        raise ValueError("上交所收盘快照不完整")
    result = {}
    for code, name, close, volume, phase in doc["list"]:
        # The exchange feed also carries B shares and STAR depositary receipts.
        if not any(re.fullmatch(pattern, code) for pattern in BOARD.values()):
            continue
        if isinstance(phase, str) and phase[2:3] == "0":
            continue  # Not yet listed. The roster consistency check still applies.
        if code in result:
            raise ValueError(f"{code} 收盘快照重复")
        if not isinstance(name, str) or not name.strip():
            raise ValueError(f"{code} 缺少当日证券简称")
        # TradingPhaseCode first character: E = closed, P = suspended.
        # During suspensions a feed may carry forward yesterday's close.
        if not isinstance(phase, str) or not phase.startswith(("E", "P")) or phase[2:3] != "1":
            raise ValueError(f"{code} 非收盘或非在市状态")
        if type(volume) not in (float, int) or not math.isfinite(volume) or volume < 0:
            raise ValueError(f"{code} 成交量异常")
        row = dict(date=stamp.isoformat(), close=None, source=CLOSE_API)
        if phase.startswith("P"):
            row["status"] = "suspended"
        elif volume == 0:
            row["status"] = "untraded"
        elif type(close) not in (float, int) or not math.isfinite(close) or not 0 < close < 1_000_000:
            raise ValueError(f"{code} 收盘价异常")
        else:
            row["close"] = close
        result[code] = (name.strip(), row)
    if not any(row["close"] is not None for _, row in result.values()):
        raise ValueError("上交所未返回有效 A 股收盘价")
    return stamp, result


def snapshot(client, end, previous=None):
    """Return only a current roster matched bidirectionally to its closing feed."""
    stamp, closes = _closes(_fetch(client, CLOSE_API), end)
    stocks = {}
    for board, pattern in BOARD.items():
        before = len(stocks)
        for row in _roster(client, board, previous):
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
                raise ValueError(f"{code} 缺少收盘快照")
            name, quote = closes[code]
            stocks[code] = dict(code=code, name=name, listed=listed.isoformat(),
                                industry=row.get("CSRC_CODE_DESC") or "", quotes=[quote])
        if len(stocks) == before:
            raise ValueError("上交所板块股票名单为空")
    if stocks.keys() != closes.keys():
        raise ValueError("上交所收盘快照存在未在股票名单中确认的 A 股")
    return stamp.isoformat(), [stocks[code] for code in sorted(stocks)]
