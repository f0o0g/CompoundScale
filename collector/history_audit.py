"""Verify a full, self-contained history candidate against its archived SSE sources.

Run `python -m collector.history_audit BATCH_DIR`. This is read-only and offline.
Incremental job folders that omit the previous release's source pages are not
self-contained candidates and must first be merged with their original archive.
"""
import argparse
from collections import Counter, defaultdict
from datetime import date
import json
from pathlib import Path
import re
from urllib.parse import parse_qs, urlsplit

from .__main__ import digest
from .history_events import DELIST_URL, delistings, suspension_url, suspensions
from .history_prices import parse_prices
from .universe import BOARD, CLOSE_API, DAILY_API, LIST_API, _closes, _day


def _archive(folder, manifest):
    files, sources = set(), {}
    for entry in manifest["files"]:
        path = (folder / entry["path"]).resolve()
        if not path.is_relative_to(folder) or path in files:
            raise ValueError("原件目录越界或路径重复")
        files.add(path)
        if digest(path.read_bytes()) != entry["sha256"]:
            raise ValueError(f"{path.name} 原件校验失败")
        if entry.get("url"):
            if entry["url"] in sources:
                raise ValueError("同一候选批次出现重复来源")
            sources[entry["url"]] = path
    if not manifest["complete"] or not {folder / "batch.json", folder / "audit.json"} <= files:
        raise ValueError("缺少已核验的完整批次或审计区间")
    return sources


def _benchmark(doc, start, end):
    if (doc.get("code") != "000001" or doc["begin"] != 0 or doc["end"] != doc["total"]
            or doc["total"] != len(doc["kline"])):
        raise ValueError("上证指数交易日原件不完整")
    days = [_day(d).isoformat() for d, close in doc["kline"] if close > 0]
    if days != sorted(set(days)) or len(days) != doc["total"] or end not in days:
        raise ValueError("上证指数交易日顺序或收盘数据无效")
    return [day for day in days if start <= day <= end]


def _current(sources, end):
    members = {}
    for url, path in sources.items():
        if not url.startswith(LIST_API) or url == DELIST_URL:
            continue
        params = parse_qs(urlsplit(url).query)
        board = params["STOCK_TYPE"][0]
        page = json.loads(path.read_bytes())["pageHelp"]
        if page["pageCount"] != 1 or len(page["data"]) != page["total"]:
            raise ValueError("最新名录分页不完整")
        for record in page["data"]:
            code = record["A_STOCK_CODE"]
            if board == "8" and re.fullmatch(r"689[0-9]{3}", code):
                continue
            listed = _day(record["LIST_DATE"]).isoformat()
            if listed > end:
                continue
            if not re.fullmatch(BOARD[board], code) or code in members:
                raise ValueError("最新名录证券代码重复或板块错误")
            members[code] = listed
    feed = DAILY_API if DAILY_API in sources else CLOSE_API
    stamp, quotes = _closes(json.loads(sources[feed].read_bytes()), date.fromisoformat(end),
                            extended=feed == DAILY_API)
    if stamp.isoformat() != end or quotes.keys() != members.keys():
        raise ValueError("每日快照与两板名录原件不一致")
    return members, quotes


def _verify_quotes(stock, original, days, halted, start):
    code = stock["code"]
    stop = stock.get("delisted") or "9999-12-31"
    first = max(stock["listed"], min(stock.get("coverage_from", start), start))
    expected = {d for d in days if first <= d < stop}
    actual = {q["date"]: q for q in stock["quotes"]}
    if (len(actual) != len(stock["quotes"]) or not expected <= actual.keys()
            or not actual.keys() <= set(days) or any(not stock["listed"] <= d < stop for d in actual)):
        raise ValueError(f"{code} 上市期间内交易日缺漏、重复或越界")
    counts = Counter()
    for d, q in actual.items():
        old = original.get(d)
        if d in halted:
            if q["close"] is not None or q.get("status") != "suspended" or (old and old["close"] is not None):
                raise ValueError(f"{code} {d} 停牌与价格记录冲突")
            status = "suspended"
        elif not old or old["close"] != q["close"] or old.get("status") != q.get("status"):
            raise ValueError(f"{code} {d} 未找到对应的交易所日线原件")
        else:
            status = q.get("status", "priced")
        counts[status] += 1
        if d >= start:
            counts["window_" + status] += 1
    return counts


def audit(folder):
    folder = folder.resolve()
    manifest = json.loads((folder / "manifest.json").read_bytes())
    sources = _archive(folder, manifest)
    batch = json.loads((folder / "batch.json").read_bytes())
    report = json.loads((folder / "audit.json").read_bytes())
    start, end = report["start"], batch["as_of"]
    calendar = batch["calendar"]
    if not manifest["from_date"] <= start <= end or end != manifest["to_date"]:
        raise ValueError("批次与审计区间不一致")
    def raw(url):
        return json.loads(sources[url].read_bytes())

    days = _benchmark(raw(calendar["source"]), manifest["from_date"], end)
    if days != calendar["dates"]:
        raise ValueError("日历与指数原件不一致")
    current, closes = _current(sources, end)
    if batch["rosters"][end]["members"] != current:
        raise ValueError("在市证券身份与上交所名录不符")
    retired = delistings(raw(DELIST_URL), start, end)
    stocks = {s["code"]: s for s in batch["securities"]}
    if (len(stocks) != len(batch["securities"]) or stocks.keys() != set(manifest["codes"])
            or stocks.keys() != current.keys() | retired.keys() or current.keys() & retired.keys()):
        raise ValueError("证券清单与在市、退市原件不符")
    events = defaultdict(set)
    for year in sorted({int(d[:4]) for d in days}):
        for code, dates in suspensions(raw(suspension_url(year)), year, days).items():
            events[code].update(dates)
    counts = Counter()
    for code, stock in stocks.items():
        if code in retired:
            if any(stock[k] != retired[code][k] for k in ("listed", "delisted")):
                raise ValueError(f"{code} 退市证券身份不符")
        else:
            if stock["listed"] != current[code] or stock.get("delisted") or stock.get("absence_observed"):
                raise ValueError(f"{code} 最新在市证券身份不符")
            if not stock["quotes"] or stock["quotes"][-1] != closes[code][1]:
                raise ValueError(f"{code} 未保留最新收盘快照")
        quoted = parse_prices(raw(stock["quote_source"]), code)
        counts.update(_verify_quotes(stock, quoted, days, events[code], start))
        counts["without_filings"] += not stock["filings"]
        counts["without_shares"] += not stock["shares"]
    for key in ("priced", "suspended", "untraded"):
        if (counts[key] != report["groups"]["all"].get(key, 0)
                or counts["window_" + key] != report["groups"]["last_year"].get(key, 0)):
            raise ValueError("原件重算结果与审计报告不符")
    return dict(batch_id=manifest["batch_id"], start=start, end=end, active=len(current),
                retired=len(retired), sessions=len(days), window_sessions=sum(d >= start for d in days),
                verified_roster_dates=sorted(batch["rosters"]), sources=len(sources), **counts)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="离线复核历史候选批次中的交易日、证券身份和逐日行情")
    parser.add_argument("directory", type=Path)
    print(json.dumps(audit(parser.parse_args().directory), ensure_ascii=False, indent=2))
