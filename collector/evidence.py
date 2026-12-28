"""Offline supplement for manually reviewed notices and archived SSE rosters.

python -m collector.evidence --previous OLD --input evidence.json --output NEW
python -m collector.evidence --previous OLD --roster SSE_DAY [--roster ...] --output NEW

Amounts are CNY, shares are individual shares. A human checks transcription
against the attached originals. Hashes check file integrity, not authorship.
"""
import argparse
from datetime import date
from decimal import Decimal, ROUND_HALF_UP
import json
import math
from pathlib import Path
import re
import sys
from urllib.parse import urlsplit

from .__main__ import digest, write_json
from .bulk import previous_batch
from .provenance import inherit_originals, original_files, publication, write_original
from .universe import CLOSE_API, DAILY_API, LIST_API, LIST_PAGE, _parse_snapshot

FIELDS = {"pub", "source", "raw_path", "raw_sha256", "locator"}
KEYS = {"filings": "period", "shares": "date", "dividends": "id"}
UNITS = {"amount": "CNY", "shares": "shares"}


def _distinct(pairs):
    result = {}
    for k, value in pairs:
        if k in result:
            raise ValueError("证据 JSON 字段重复")
        result[k] = value
    return result


def _day(value):
    if not isinstance(value, str) or date.fromisoformat(value).isoformat() != value:
        raise ValueError("日期须为 YYYY-MM-DD")
    return value


def _quantity(n, minimum=0):
    if type(n) is not int or not minimum <= n <= 10**15:
        raise ValueError("股数须为范围内的整数")
    return n


def _number(n):
    if type(n) not in (int, float) or not math.isfinite(n) or abs(n) > 10**16:
        raise ValueError("金额或每股数据无效")
    return n


def _cash(n):
    n = _number(n)
    if n <= 0 or Decimal(str(n)).as_tuple().exponent < -2:
        raise ValueError("实际派现金额必须为正并精确到分")
    return n


def _reference(item, root, folder, index, asof):
    pub = publication(item["pub"])
    if pub[:10] > asof:
        raise ValueError("公告晚于当前行情日")
    source, name, locator = item["source"], item["raw_path"], item["locator"]
    parsed = urlsplit(source)
    if (not source.startswith("https://") or not parsed.hostname or parsed.username is not None
            or parsed.password is not None or len(source) > 2048 or any(c.isspace() for c in source)):
        raise ValueError("公告须附公开的 HTTPS 原文地址")
    if not isinstance(locator, str) or not locator.strip() or len(locator) > 240:
        raise ValueError("须填写原件页码或表格位置")
    path = (root / name).resolve()
    if (Path(name).is_absolute() or ":" in name or ".." in Path(name).parts
            or not path.is_relative_to(root) or not path.is_file()):
        raise ValueError("原件须为证据清单目录内的相对路径")
    checksum = item["raw_sha256"]
    dest = write_original(folder, index, path.read_bytes(), checksum)
    return dict(pub=pub, source=source, locator=locator.strip(), verified=True,
                raw_path=dest, raw_sha256=checksum)


def _payout(row, stock, asof):
    ex, paid = _day(row["ex"]), _day(row["paid"])
    year = row["year"]
    if (type(year) is not int or not 1990 <= year <= int(ex[:4]) or
            not stock["listed"] <= ex <= paid <= asof or ex >= (stock.get("delisted") or "9999-12-31")):
        raise ValueError("财年、除息日、实际发放日或上市期间冲突")
    if "record" in row and not stock["listed"] <= _day(row["record"]) < ex:
        raise ValueError("股权登记日须早于除息日")
    if _quantity(row["record_a"], 1) != _quantity(row["base_a"], 1) + _quantity(row["buyback_a"]):
        raise ValueError("登记 A 股扣减回购股后与实际参与股数不符")
    rate = Decimal(str(_number(row["per_ten"])))
    if rate <= 0 or rate.as_tuple().exponent < -10:
        raise ValueError("每十股税前派息无效")
    amount = rate * row["base_a"] / 10
    if amount > 10**16 or Decimal(str(_cash(row["cash_a"]))) != amount.quantize(
            Decimal("0.01"), rounding=ROUND_HALF_UP):
        raise ValueError("披露的 A 股派现总额与参与股数和税前派息不符")
    if "cash_h_cny" in row:
        _cash(row["cash_h_cny"])


def _record(table, fields, stock, asof, older):
    key = KEYS[table]
    value = fields[key]
    if table == "dividends":
        if not isinstance(value, str) or not re.fullmatch(r"[a-zA-Z0-9_.-]{1,128}", value):
            raise ValueError("无效分红事件编号")
    elif _day(value) > asof:
        raise ValueError("业务日期晚于当前行情日")
    if table == "filings" and (not value.endswith(("-03-31", "-06-30", "-09-30", "-12-31"))
                               or value > fields["pub"][:10]):
        raise ValueError("报告期或披露日期无效")
    if "cancelled" in fields:
        if (fields["cancelled"] is not True or set(fields) != {key, "cancelled", "pub"}
                or not older or older.get("cancelled")):
            raise ValueError("撤销须指向可核对的上一版本，且不得另附金额")
        if table == "dividends":
            fields.update(ex=older["ex"], year=older["year"])
        elif table == "filings":
            fields.update(profit=None, equity=None)
        return
    columns = set(fields) - {key, "pub"}
    if table == "filings":
        if columns != {"profit", "equity"} or fields["profit"] is None and fields["equity"] is None:
            raise ValueError("须明确填写归母净利润和归母普通股净资产，单项缺失请用 null")
        for name in columns:
            if fields[name] is not None:
                _number(fields[name])
    elif table == "shares":
        if (columns != {"total", "a", "h", "other"} or
                _quantity(fields["total"], 1) != _quantity(fields["a"], 1)
                + _quantity(fields["h"]) + _quantity(fields["other"])):
            raise ValueError("A、H 及其他股类合计须等于总股本")
    else:
        if columns - {"record", "cash_h_cny"} != {
                "ex", "paid", "year", "record_a", "base_a", "buyback_a", "per_ten", "cash_a"}:
            raise ValueError("实施分红须列明财年、除息和发放日、登记及参与股数、回购扣减、税前派息和总额")
        _payout(fields, stock, asof)


def _review(fields, stock, asof):
    if set(fields) != {"since", "until", "pub", "ids", "zero"}:
        raise ValueError("复核须给出起止日期、完整实施事件编号和明确的零分红标志")
    start, end, pub = _day(fields["since"]), _day(fields["until"]), fields["pub"]
    if not stock["listed"] <= start <= end <= asof:
        raise ValueError("复核区间无效")
    ids = fields["ids"]
    if (not isinstance(ids, list) or type(fields["zero"]) is not bool
            or fields["zero"] != (not ids) or (not ids and pub[:10] < end)):
        raise ValueError("无分红须有覆盖全期的明确证据，不能由空列表推断")
    latest = {}
    for event in stock["dividends"]:
        when = publication(event["pub"])
        if len(pub) == 10:
            visible = when[:10] <= pub
        else:
            visible = when <= pub and (len(when) > 10 or when < pub[:10])
        if visible and (event["id"] not in latest or when > publication(latest[event["id"]]["pub"])):
            latest[event["id"]] = event
    included = [r for r in latest.values() if not r.get("cancelled") and start <= r["ex"] <= end]
    if (sorted(ids) != sorted(r["id"] for r in included)
            or any(not r.get("verified") or not r.get("raw_sha256") for r in included)):
        raise ValueError("有效事件未逐笔核实、遗漏、重复或与分红区间不符")
    fields["ids"] = sorted(ids)


def _merge(stock, table, items, root, folder, index, asof, counts):
    if not isinstance(items, list):
        raise ValueError("证据记录必须为列表")
    review = table == "dividend_reviews"
    def identity(r):
        return (r["since"], r["until"]) if review else r[KEYS[table]]
    records = {(identity(r), publication(r["pub"])): r for r in stock.get(table, [])}
    for item in sorted(items, key=lambda r: publication(r["pub"])):
        ref = _reference(item, root, folder, index, asof)
        fields = {key: item[key] for key in sorted(item.keys() - FIELDS)}
        fields["pub"] = pub = ref["pub"]
        key = identity(fields)
        if table == "dividends" and key in stock.get("dividend_aliases", {}):
            raise ValueError(f"同笔派息已有记录，请复用原事件编号 {stock['dividend_aliases'][key]}")
        prior = [k for k in records if k[0] == key and k[1] < pub]
        if review:
            _review(fields, stock, asof)
        else:
            _record(table, fields, stock, asof, records[max(prior)] if prior else None)
        row = dict(fields, **ref)
        current = records.get((key, pub))
        if current == row:
            counts["unchanged"] += 1
            continue
        if current and (current.get("verified") or current.get("cancelled")
                        or row.get("cancelled") or any(current.get(k) is not None and current[k] != v
                        for k, v in fields.items() if k != "pub")):
            raise ValueError("已存在相同披露时间的不同版本，须给出真实更正时间")
        if table == "dividends" and not row.get("cancelled"):
            for event in records.values():
                if (event["id"] != key and (event["year"], event["ex"], event.get("per_ten")) ==
                        (row["year"], row["ex"], row["per_ten"])):
                    raise ValueError("同笔派息已有记录，请复用原事件编号")
        records[key, pub] = row
        counts["cancelled" if row.get("cancelled") else "reviews" if review else
               "updated" if current or prior else "added"] += 1
    stock[table] = [records[key] for key in sorted(records)]


def _supplement(batch, path, folder, index, counts):
    doc = json.loads(path.read_bytes(), object_pairs_hook=_distinct)
    if (set(doc) != {"reviewed", "units", "securities"} or doc["reviewed"] is not True
            or doc["units"] != UNITS or not doc["securities"]):
        raise ValueError("须确认人工核对完成并使用人民币元和股")
    stocks = {s["code"]: s for s in batch["securities"]}
    seen = set()
    for section in doc["securities"]:
        code = section["code"]
        if code not in stocks or code in seen or stocks[code]["listed"] != section["listed"]:
            raise ValueError("证券身份重复、上市日期不符或证券未纳入原批次")
        seen.add(code)
        tables = (*KEYS, "dividend_reviews")
        if set(section) - {"code", "listed", *tables} or not any(section.get(t) for t in tables):
            raise ValueError("未提供可核验的证券记录或包含未识别的字段")
        stock = stocks[code]
        for table in tables:
            if table in section:
                _merge(stock, table, section[table], path.resolve().parent, folder,
                       index, batch["as_of"], counts)
        if any(row.get("h") for row in stock["shares"]):
            stock["has_h"] = True


def _exchange_pages(path):
    entries = {}
    for item in json.loads((path / "manifest.json").read_bytes())["files"]:
        url = item.get("url", "")
        if url not in (CLOSE_API, DAILY_API) and not url.startswith(LIST_API):
            continue
        if url in entries:
            raise ValueError("名录原件来源重复")
        entries[url] = item
    return entries


def _raw_page(path, entry):
    src = path / entry["path"]
    if src.resolve().parent != path.resolve() or src.name != entry["path"]:
        raise ValueError("名录原件路径无效")
    raw = src.read_bytes()
    if digest(raw) != entry["sha256"]:
        raise ValueError("名录原件校验失败")
    return raw


def _roster(batch, archive, folder, index, counts):
    """A dated two-board close, never today's roster projected backwards."""
    old = previous_batch(archive)
    stamp = _day(old["as_of"])
    if old.get("universe") != "sse_a" or old.get("roster_date") != stamp or stamp > batch["as_of"]:
        raise ValueError("名录必须来自不晚于当前行情日的沪市全市场批次")
    pages = _exchange_pages(archive)
    originals = {}
    def fetch(url):
        if url not in pages:
            raise ValueError("历史名录缺少当日上交所收盘行情或两板名录原件")
        raw = _raw_page(archive, pages[url])
        originals[url] = raw
        return json.loads(raw)

    actual, stocks = _parse_snapshot(fetch, DAILY_API if DAILY_API in pages else CLOSE_API,
                                     date.fromisoformat(stamp))
    members = {s["code"]: s["listed"] for s in stocks}
    observed = {s["code"]: s["listed"] for s in old["securities"]
                if not s.get("delisted") and not s.get("absence_observed")}
    if (actual != stamp or len(members) != old["roster_count"] or members != observed
            or old.get("rosters", {}).get(stamp, {}).get("members", members) != members):
        raise ValueError("归档日期、证券身份或数量与上交所当日原件不符")
    for stock in batch["securities"]:
        code = stock["code"]
        if code in members and (members[code] != stock["listed"]
                                or stamp >= (stock.get("delisted") or "9999-12-31")):
            raise ValueError("历史上市身份冲突，需先核验重新上市或退市日期")
    rosters = batch.setdefault("rosters", {})
    counts_by_day = batch.setdefault("roster_history", {})
    if ((stamp in rosters and rosters[stamp]["members"] != members)
            or counts_by_day.get(stamp, len(members)) != len(members)):
        raise ValueError("已有同日名录与历史原件冲突")
    roster = rosters.setdefault(stamp, dict(source=LIST_PAGE, members=members))
    if roster.get("raw_sources"):
        counts["unchanged"] += 1
        return
    roster["raw_sources"] = {url: write_original(folder, index, raw, pages[url]["sha256"])
                             for url, raw in originals.items()}
    counts_by_day[stamp] = len(members)
    calendar = batch.setdefault("calendar", dict(source=LIST_PAGE, dates=[]))
    calendar["dates"] = sorted(set(calendar["dates"]) | {stamp})
    if LIST_PAGE not in calendar["source"]:
        calendar["source"] += " · " + LIST_PAGE
    counts["rosters"] += 1


def supplement(previous, folder, evidence=None, rosters=()):
    """Build a new candidate without editing a published release or contacting providers."""
    if not evidence and not rosters:
        raise ValueError("须指定已核验的公告清单或历史名录批次")
    batch = previous_batch(previous)
    if folder.exists() and (not folder.is_dir() or any(folder.iterdir())):
        raise ValueError("须使用全新的空目录")
    folder.mkdir(parents=True, exist_ok=True)
    index = batch.setdefault("evidence_files", {})
    inherit_originals(previous, folder, index)
    counts = dict(added=0, updated=0, cancelled=0, reviews=0, rosters=0, unchanged=0)
    if evidence:
        _supplement(batch, evidence, folder, index, counts)
    for archive in rosters:
        _roster(batch, archive, folder, index, counts)
    files = original_files(index)
    # Preserve the current day's independently verifiable SSE snapshot. These
    # originals may be needed later for an offline late-disclosure review.
    for entry in _exchange_pages(previous).values():
        if not re.fullmatch(r"sse-[a-f0-9]{20}\.json", entry["path"]):
            continue
        raw = _raw_page(previous, entry)
        with (folder / entry["path"]).open("xb") as sink:
            sink.write(raw)
        files.append(entry)
    write_json(folder / "evidence-result.json", counts)
    write_json(folder / "batch.json", batch)
    checksum = digest((folder / "batch.json").read_bytes())
    files.insert(0, dict(path="batch.json", sha256=checksum))
    files.append(dict(path="evidence-result.json", sha256=digest((folder / "evidence-result.json").read_bytes())))
    stocks = batch["securities"]
    first = min(s.get("coverage_from") or (s["quotes"][0]["date"] if s["quotes"] else batch["as_of"])
                for s in stocks)
    write_json(folder / "manifest.json", dict(complete=True, batch_id=checksum[:20], files=files,
        from_date=first,
        to_date=batch["as_of"], codes=[s["code"] for s in stocks],
        units=dict(UNITS, price="CNY/share", volume="shares")))
    return counts


def main():
    parser = argparse.ArgumentParser(description="离线核验公告原件、修订和历史名录，生成新候选批次")
    parser.add_argument("--previous", type=Path, required=True, help="上次已发布批次目录")
    parser.add_argument("--output", type=Path, required=True, help="新的空目录")
    parser.add_argument("--input", type=Path, help="人工逐条核验的 JSON 清单，附件相对清单存放")
    parser.add_argument("--roster", type=Path, action="append", default=[], help="有原件的历史收盘批次，可重复")
    args = parser.parse_args()
    try:
        result = supplement(args.previous, args.output, args.input, args.roster)
    except (KeyError, IndexError, TypeError, OSError, ValueError, OverflowError, AttributeError) as exc:
        print("证据补采失败，未发布", str(exc) if isinstance(exc, ValueError) else type(exc).__name__,
              file=sys.stderr)
        return 1
    print(json.dumps(result))
    return 0


if __name__ == "__main__":
    sys.exit(main())

