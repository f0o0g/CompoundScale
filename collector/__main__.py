"""Public-source Shanghai collector. All business calculations stay in C++."""
import argparse
import hashlib
import json
import math
import os
from datetime import date, datetime, timedelta, timezone
from pathlib import Path
import re
import sys
import time
from urllib.parse import urlencode
from urllib.error import HTTPError
from urllib.request import Request, urlopen
from .refresh import ERRORS, Refresh

SHANGHAI = timezone(timedelta(hours=8))
PILOT = ("600900", "601600", "600519", "600887", "600031", "600104",
         "600048", "688256", "688472", "600309")
BASE = "https://datacenter-web.eastmoney.com/api/data/v1/get?"
KLINE = "https://web.ifzq.gtimg.cn/appstock/app/fqkline/get?param="
MEMBERS = "https://oss-ch.csindex.com.cn/static/html/csindex/public/uploads/file/autofile/cons/000001cons.xls"
TABLES = {
    "ORG_BASICINFO": "SECURITY_CODE,SECURITY_NAME_ABBR,LISTING_DATE,SWINDUSTRY_NAME2,CSRC_INDUSTRY_NAME",
    "EH_EQUITY": ("SECURITY_CODE,END_DATE,NOTICE_DATE,TOTAL_SHARES,TOTAL_A_SHARES,"
                  "H_FREE_SHARE,LIMITED_H_SHARES,INFO_CODE"),
    "FINANCE_GINCOME": ("SECURITY_CODE,REPORT_DATE,NOTICE_DATE,UPDATE_DATE,CURRENCY,"
                        "PARENT_NETPROFIT"),
    "FINANCE_GBALANCE": ("SECURITY_CODE,REPORT_DATE,NOTICE_DATE,UPDATE_DATE,CURRENCY,"
                         "TOTAL_PARENT_EQUITY,OTHER_EQUITY_TOOL,PREFERRED_SHARES,PERPETUAL_BOND"),
    "BONUS": ("SECURITY_CODE,EX_DIVIDEND_DATE,REPORT_DATE,NOTICE_DATE,ASSIGN_PROGRESS,"
              "PRETAX_BONUS_RMB,TOTAL_SHARES"),
}

# These map only raw statement lines. Ratios, cash flow and debt are calculated
# by the C++ engine when the user selects a trading date.
ANNUAL = {
    "FINANCE_GINCOME": {
        "revenue": "OPERATE_INCOME", "cost": "OPERATE_COST",
        "net_profit": "NETPROFIT", "profit": "PARENT_NETPROFIT",
        "adjusted_profit": "DEDUCT_PARENT_NETPROFIT", "eps": "BASIC_EPS",
        "interest_expense": "FE_INTEREST_EXPENSE", "tax": "INCOME_TAX",
        "profit_before_tax": "TOTAL_PROFIT",
    },
    "FINANCE_GBALANCE": {
        "equity": "TOTAL_PARENT_EQUITY", "total_equity": "TOTAL_EQUITY",
        "assets": "TOTAL_ASSETS", "liabilities": "TOTAL_LIABILITIES",
        "goodwill": "GOODWILL", "current_assets": "TOTAL_CURRENT_ASSETS",
        "current_liabilities": "TOTAL_CURRENT_LIAB",
        "cash": "MONETARYFUNDS", "receivables": "ACCOUNTS_RECE", "inventory": "INVENTORY",
        "short_loan": "SHORT_LOAN", "long_loan": "LONG_LOAN", "bonds": "BOND_PAYABLE",
        "lease": "LEASE_LIAB", "due": "NONCURRENT_LIAB_1YEAR", "short_bonds": "SHORT_BOND_PAYABLE",
    },
    "FINANCE_GCASHFLOW": {
        "ocf": "NETCASH_OPERATE", "capex": "CONSTRUCT_LONG_ASSET",
    },
}

EARNINGS = {key: ANNUAL["FINANCE_GINCOME"][key]
            for key in ("revenue", "net_profit", "profit", "eps")}


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def write_json(path, data):
    raw = json.dumps(data, ensure_ascii=False, allow_nan=False, separators=(",", ":"))
    tmp = path.with_suffix(".part")
    tmp.write_bytes((raw + "\n").encode("utf-8"))
    # On Windows the server can briefly hold a progress file open during
    # polling. Leave the published file intact until replacement succeeds.
    for attempt in range(8):
        try:
            tmp.replace(path)
            return
        except PermissionError as exc:
            if getattr(exc, "winerror", None) not in (5, 32, 33) or attempt == 7:
                raise
            time.sleep(.005 * 2**attempt)


def day(value):
    return date.fromisoformat(value[:10]).isoformat()


class Downloads:
    """Keep original payloads, with a restart checkpoint for each finished request."""
    def __init__(self, folder, pause=0.5):
        self.folder = folder
        self.pause = pause
        self.index = {}
        self.checkpoint = folder / "progress.json"
        if self.checkpoint.exists():
            self.index = json.loads(self.checkpoint.read_bytes())

    def get(self, url):
        key = digest(url.encode())
        dest = self.folder / ("raw-" + key[:20] + ".json")
        cached = self.index.get(key, {})
        if dest.is_file() and digest(dest.read_bytes()) == cached.get("sha256"):
            return json.loads(dest.read_bytes())
        for attempt in range(3):
            time.sleep(self.pause if not attempt else 2 ** attempt)
            try:
                request = Request(url, headers={"User-Agent": "CompoundScale/1.0"})
                with urlopen(request, timeout=15) as response:
                    body = response.read(12_000_001)
                if len(body) > 12_000_000:
                    raise ValueError("超出单次响应限制")
                result = json.loads(body)
                if not isinstance(result, dict) or not (
                    result.get("success") or result.get("code") == 0
                ):
                    raise ValueError("数据源拒绝请求或结构变化")
                break
            except HTTPError:
                raise
            except OSError:
                if attempt == 2:
                    raise
        dest.write_bytes(body)
        self.index[key] = {
            "path": dest.name, "sha256": digest(body), "url": url,
            "fetched_at": datetime.now(SHANGHAI).isoformat(timespec="seconds"),
        }
        write_json(self.checkpoint, self.index)
        return result


def reports(client, table, codes, start, annual=False, earnings=False):
    """Download the entire small universe in one set of paginated queries."""
    report = "RPT_SHAREBONUS_DET" if table == "BONUS" else "RPT_F10_" + table
    where = '(SECURITY_CODE in (' + ','.join('"' + c + '"' for c in codes) + '))'
    if earnings:
        # This optional request is separate from the inputs to the legacy valuation engine.
        where += "(REPORT_DATE>='1990-01-01')"
        columns = "SECURITY_CODE,REPORT_DATE,NOTICE_DATE,UPDATE_DATE,CURRENCY," + ",".join(EARNINGS.values())
    elif annual:
        where += '(REPORT_TYPE="年报")' + f"(REPORT_DATE>='{max(1990,start.year - 12)}-01-01')"
        columns = "SECURITY_CODE,REPORT_DATE,NOTICE_DATE,UPDATE_DATE,CURRENCY," + ",".join(ANNUAL[table].values())
    else:
        columns = TABLES[table]
        if table.startswith("FINANCE"):
            where += f"(REPORT_DATE>='{start.year - 2}-01-01')"
    params = dict(reportName=report, columns=columns, filter=where, pageSize=500)
    by_code = {code: [] for code in codes}
    for page in range(1, 101):
        url = BASE + urlencode(dict(params, pageNumber=page))
        result = client.get(url)["result"]
        if not result or not result["data"]:
            raise ValueError(f"{report} 未返回记录")
        for row in result["data"]:
            by_code[row["SECURITY_CODE"]].append(row)
        if page == result["pages"]:
            if sum(map(len, by_code.values())) != result["count"]:
                raise ValueError(f"{report} 分页结果不完整")
            return by_code
    raise ValueError("分页超出验证批次容量")


def earnings_accounts(rows, code, end, previous):
    """Preserve cumulative consolidated figures as known on each publication date."""
    history = {(r["period"], r["pub"]): r for r in previous if r["pub"] <= end}
    fresh = {}
    source = f"https://emweb.eastmoney.com/PC_HSF10/FinanceAnalysis/Index?type=web&code=SH{code}"
    for row in rows:
        period = day(row["REPORT_DATE"])
        if (not period.endswith(("-03-31", "-06-30", "-09-30", "-12-31"))
                or not row["NOTICE_DATE"] or row["CURRENCY"] != "CNY"):
            continue
        pub = max(day(row["NOTICE_DATE"]), day(row.get("UPDATE_DATE") or row["NOTICE_DATE"]))
        if not period <= pub <= end:
            continue
        item = dict(period=period, pub=pub, source=source)
        for key, column in EARNINGS.items():
            value = row.get(column)
            if value is not None and (type(value) not in (int, float) or not math.isfinite(value)):
                raise ValueError(f"{code} 累计利润表字段无效")
            item[key] = value
        if (period, pub) in fresh and fresh[period, pub] != item:
            raise ValueError(f"{code} 同一版本的累计利润表冲突")
        fresh[period, pub] = item
    for (period, pub), item in sorted(fresh.items()):
        if (period, pub) in history and history[period, pub] != item:
            # A vendor may silently replace a value. Date that correction on
            # first observation, retaining the previously observed version.
            latest = max(d for p, d in history if p == period)
            if (latest >= end or pub != max(d for p, d in fresh if p == period)
                    or dict(item, pub=latest) == history[period, latest]):
                continue
            pub = item["pub"] = end
        history[period, pub] = item
    return [history[k] for k in sorted(history)]


def collect_earnings(client, codes, start, end, old):
    previous = {code: [r for r in old.get(code, {}).get("earnings", []) if r["pub"] <= end]
                for code in codes}
    try:
        table = reports(client, "FINANCE_GINCOME", codes, start, earnings=True)
        # A missing column across an entire symbol is a failed extraction,
        # not a new revision that should erase the previous observations.
        for rows in table.values():
            columns = {field for row in rows for field in row}
            if not columns.issuperset(EARNINGS.values()):
                raise ValueError("累计利润表的证券或字段不完整")
        return {code: earnings_accounts(table[code], code, end, previous[code]) for code in codes}, ""
    except (ValueError, KeyError, TypeError, OSError, IndexError, OverflowError, AttributeError) as exc:
        warning = "本轮未更新累计利润表，沿用已有记录。"
        print(warning, type(exc).__name__, file=sys.stderr)
        return previous, warning


def _statements(inputs, code, end, source, *, annual=False):
    """Apply statement revisions in disclosure order, never in page order."""
    periods = {}
    for rows, fields in inputs:
        for row in rows:
            dt = day(row["REPORT_DATE"])
            if (annual and not dt.endswith("-12-31")) or row["CURRENCY"] != "CNY" or not row["NOTICE_DATE"]:
                continue
            pub = max(day(row["NOTICE_DATE"]), day(row.get("UPDATE_DATE") or row["NOTICE_DATE"]))
            if not dt <= pub <= end:
                continue
            changes = periods.setdefault(dt, {}).setdefault(pub, {})
            for key, field in fields.items():
                value = row.get(field)
                if not annual and key == "equity" and any(row.get(k) for k in (
                        "OTHER_EQUITY_TOOL", "PREFERRED_SHARES", "PERPETUAL_BOND")):
                    value = None
                if key in changes and changes[key] != value:
                    raise ValueError(f"{code} {dt} 同一披露版本的 {key} 冲突")
                changes[key] = value
    for dt, updates in sorted(periods.items()):
        # The annual view combines all available statements. For valuation,
        # a published income statement alone already supports PE (and vice versa).
        required = set().union(*updates.values()) if annual else set()
        facts = {} if annual else {"profit": None, "equity": None}
        for pub, change in sorted(updates.items()):
            facts.update(change)
            if required.issubset(facts):
                yield dict(facts, period=dt, pub=pub, source=source)


def annual_accounts(tables, code, end, previous):
    """Retain each observed revision instead of projecting current values back in time."""
    history = {(f["period"], f["pub"]): f for f in previous if f["pub"] <= end}
    source = f"https://emweb.eastmoney.com/PC_HSF10/FinanceAnalysis/Index?type=web&code=SH{code}"
    inputs = [(tables[table][code], fields) for table, fields in ANNUAL.items()]
    fresh = list(_statements(inputs, code, end, source, annual=True))
    newest = {r["period"]: r["pub"] for r in fresh}
    for item in fresh:
        dt, pub = item["period"], item["pub"]
        key = (dt, pub)
        # New columns in a known version are not corrections to existing values.
        if key in history and any(item.get(k) != v for k,v in history[key].items()):
            # A data vendor may correct a value without changing the timestamp.
            # Retain the observed record and date the replacement conservatively.
            latest = max((k for k in history if k[0] == dt))
            if pub != newest[dt] or latest[1] >= end or dict(history[latest], pub=pub) == item:
                continue
            item["pub"] = end
            key = (dt, end)
        history[key] = item
    return [history[k] for k in sorted(history)]


def quotes(client, code, start, end, previous):
    """The day array is unadjusted. Keep <= 600 calendar days per request."""
    by_date = {q["date"]: q for q in previous if start.isoformat() <= q["date"] <= end.isoformat()}
    cursor = start
    if by_date and min(by_date) <= (start + timedelta(days=12)).isoformat():
        cursor = max(cursor, date.fromisoformat(max(by_date)) - timedelta(days=5))
    while cursor <= end:
        stop = min(end, cursor + timedelta(days=599))
        url = f"{KLINE}sh{code},day,{cursor},{stop},640,"
        raw = client.get(url)["data"][f"sh{code}"]
        for row in raw.get("day", []):
            dt = date.fromisoformat(row[0])
            if cursor <= dt <= stop:
                close = float(row[2])
                if not (0 < close < 1_000_000):
                    raise ValueError(f"{code} 收盘价异常")
                by_date[row[0]] = dict(date=row[0], close=close, source=url)
        cursor = stop + timedelta(days=1)
    if not by_date:
        raise ValueError(f"{code} 缺少不复权日线，未发布")
    return [by_date[d] for d in sorted(by_date)]


def capital(rows, code, end):
    source = f"https://data.eastmoney.com/gworden/{code}.html"
    out = {}
    for row in rows:
        if not row.get("END_DATE") or not row.get("NOTICE_DATE"):
            continue
        dt, pub = day(row["END_DATE"]), day(row["NOTICE_DATE"])
        if max(dt, pub) > end:
            continue
        a, total = row["TOTAL_A_SHARES"], row["TOTAL_SHARES"]
        h = (row["H_FREE_SHARE"] or 0) + (row["LIMITED_H_SHARES"] or 0)
        if not a or total != a + h:
            continue
        ref = row["INFO_CODE"]
        item = dict(date=dt, pub=pub, total=total, a=a, h=h,
                    source=f"https://data.eastmoney.com/notices/detail/{code}/{ref}.html" if ref else source)
        if (dt, pub) in out and out[dt, pub]["total"] != total:
            raise ValueError(f"{code} 股本记录冲突")
        out[dt, pub] = item
    return [out[k] for k in sorted(out)]


def accounts(income, balance, code, end):
    source = f"https://data.eastmoney.com/bbsj/{code}.html"
    return list(_statements([(income, {"profit": "PARENT_NETPROFIT"}),
                             (balance, {"equity": "TOTAL_PARENT_EQUITY"})], code, end, source))


def verified(code, filings, end, bonus):
    """Join observed ex-dates to reviewed implementation notices, never to estimates."""
    root = Path(__file__).resolve().parents[1] / "samples"
    if code == "600900":
        sample = json.loads((root / "real/batch.json").read_bytes())["securities"][0]
        official = [f for f in sample["filings"] if f["pub"][:10] <= end]
        indexed = {f["period"] for f in official}
        filings = [f for f in filings if f["period"] not in indexed] + official
    checked = json.loads((root / "dividends.json").read_bytes())
    starts = {"600048": "2022", "600309": "2022", "600519": "2024",
              "601600": "2024", "688472": "2024", "688256": "2025"}
    since = starts.get(code, "2021") + "-01-01"
    until = end
    events = {}
    for row in bonus:
        if not row["EX_DIVIDEND_DATE"] or not row["PRETAX_BONUS_RMB"]:
            continue
        ex = day(row["EX_DIVIDEND_DATE"])
        if not since <= ex <= end:
            continue
        pub = day(row["NOTICE_DATE"])
        key = code + "-" + pub
        item = checked.get(key)
        # 供应商的总股本可能包含回购股份。新事件缺实际金额时缩短覆盖区间。
        if not item or item["ex"] != ex or item["per_ten"] != row["PRETAX_BONUS_RMB"]:
            until = min(until, (date.fromisoformat(ex) - timedelta(days=1)).isoformat())
            continue
        events[key] = dict(item, pub=pub, id=key)
    expected = {k for k, v in checked.items() if k.startswith(code + "-")
                and since <= v["ex"] <= end}
    if not expected.issubset(events):
        raise ValueError(f"{code} 实施分红事件缺失或与已核实记录冲突")
    if code not in PILOT:
        since = until = ""
    return sorted(filings, key=lambda f: f["period"]), list(events.values()), since, until

def index_snapshot(client, end, stocks):
    """Use only the dated constituent file, never extrapolate membership."""
    for path in (Path(__file__).resolve().parents[1] / "samples").glob("index-*.json"):
        saved = json.loads(path.read_bytes())
        stamp = saved["as_of"]
        if date.fromisoformat(stamp) > end or saved["source"] != MEMBERS:
            continue
        for stock in stocks:
            code = stock["code"]
            if code in saved["membership"]:
                stock.setdefault("index_days", {}).setdefault(stamp, saved["membership"][code])
    latest = max(stock["quotes"][-1]["date"] for stock in stocks if stock["quotes"])
    if all(latest in stock.get("index_days", {}) for stock in stocks):
        return
    try:
        import xlrd
        with urlopen(Request(MEMBERS, headers={"User-Agent": "CompoundScale/1.0"}), timeout=12) as response:
            raw = response.read(4_000_001)
        if len(raw) > 4_000_000:
            raise ValueError("指数文件过大")
        sheet = xlrd.open_workbook(file_contents=raw).sheet_by_index(0)
        if sheet.nrows < 1000 or "Constituent Code" not in sheet.cell_value(0, 4):
            raise ValueError("指数成分文件结构变化")
        rows = [sheet.row_values(i) for i in range(1, sheet.nrows)]
        stamp = datetime.strptime(rows[0][0], "%Y%m%d").date()
        if stamp > end or any(row[1] != "000001" or row[0] != rows[0][0] for row in rows):
            raise ValueError("指数日期或代码不一致")
        members = {row[4] for row in rows}
        name = "index-" + stamp.isoformat() + ".xls"
        (client.folder / name).write_bytes(raw)
        client.index[digest(raw)] = dict(path=name, sha256=digest(raw), url=MEMBERS,
            fetched_at=datetime.now(SHANGHAI).isoformat(timespec="seconds"))
        for stock in stocks:
            stock.setdefault("index_days", {})[stamp.isoformat()] = stock["code"] in members
    except Exception as exc:
        # An unavailable optional constituent file cannot invalidate the A-share data.
        print("本批次未新增指数成分，保留已有快照", type(exc).__name__, file=sys.stderr)


def collect(folder, codes, start, end, previous=None, pause=.5, *, refresh=None):
    folder.mkdir(parents=True, exist_ok=True)
    if (folder / "manifest.json").exists():
        raise ValueError("该目录已有完成批次，请使用新的输出目录")
    old = {}
    if previous:
        source = previous / "batch.json"
        entries = json.loads((previous / "manifest.json").read_bytes())
        hashes = {f["path"]: f["sha256"] for f in entries["files"]}
        if not entries["complete"] or digest(source.read_bytes()) != hashes["batch.json"]:
            raise ValueError("前次批次校验失败")
        old = {s["code"]: s for s in json.loads(source.read_bytes())["securities"]}
    client = Downloads(folder, pause)
    tables = {key: reports(client, key, codes, start) for key in TABLES}
    try:
        yearly = {key: reports(client, key, codes, start, annual=True) for key in ANNUAL}
        financials = {code: annual_accounts(yearly, code, end.isoformat(),
                                            old.get(code, {}).get("financials", [])) for code in codes}
        annual_warning = ""
    except (ValueError, KeyError, TypeError, OSError, IndexError) as exc:
        annual_warning = "本轮未更新年报明细，沿用已有记录。"
        print(annual_warning, type(exc).__name__, file=sys.stderr)
        financials = {code: old.get(code, {}).get("financials", []) for code in codes}
    earnings, earnings_warning = collect_earnings(client, codes, start, end.isoformat(), old)
    notes_file = Path(__file__).resolve().parents[1] / "samples" / "restricted_cash.json"
    notes = json.loads(notes_file.read_bytes())
    stocks = []
    for code in codes:
        print(f"[{len(stocks)+1}/{len(codes)}] {code}", flush=True)
        meta, = tables["ORG_BASICINFO"][code]
        listed = day(meta["LISTING_DATE"])
        prev = old.get(code, {})
        prices = quotes(client, code, max(start, date.fromisoformat(listed)), end, prev.get("quotes", []))
        shares = capital(tables["EH_EQUITY"][code], code, end.isoformat())
        filings = accounts(tables["FINANCE_GINCOME"][code], tables["FINANCE_GBALANCE"][code],
                           code, end.isoformat())
        filings, dividends, since, until = verified(code, filings, end.isoformat(),
                                                    tables["BONUS"][code])
        stocks.append(dict(code=code, name=meta["SECURITY_NAME_ABBR"], listed=listed, delisted=None,
                           industry=meta["SWINDUSTRY_NAME2"] or (meta["CSRC_INDUSTRY_NAME"] or "").split("-")[-1],
                           has_h=any(row["h"] for row in shares),
                           quotes=prices, shares=shares, filings=filings, dividends=dividends,
                           financials=financials[code], earnings=earnings[code],
                           cash_notes=[n for n in notes.get(code, []) if n["pub"] <= end.isoformat()],
                           index_days=prev.get("index_days", {}),
                           dividend_since=since, dividend_until=until))
    index_snapshot(client, end, stocks)
    batch = dict(source="腾讯不复权日线、东方财富公开财务数据与已核验原件", complete=True,
                 warning="试用数据 · 历史财报修订版本尚未全部核验，部分分红与 H 股时点报价缺失。" + annual_warning + earnings_warning,
                 as_of=max(s["quotes"][-1]["date"] for s in stocks), securities=stocks)
    if refresh:
        refresh.check_date(batch["as_of"])
    write_json(folder / "batch.json", batch)
    checksum = digest((folder / "batch.json").read_bytes())
    manifest = dict(batch_id=checksum[:20], from_date=start.isoformat(), to_date=end.isoformat(),
                    codes=codes, units=dict(amount="CNY", shares="shares", price="CNY/share"),
                    complete=True, files=[dict(path="batch.json", sha256=checksum), *client.index.values()])
    write_json(folder / "manifest.json", manifest)
    print(batch["as_of"], sum(len(s["quotes"]) for s in stocks), "rows", checksum[:20])
    return batch


def main():
    parser = argparse.ArgumentParser(description="沪市主板和科创板 A 股原始数据采集")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--previous", type=Path)
    scope = parser.add_mutually_exclusive_group()
    scope.add_argument("--universe", choices=["sse_a", "pilot"], default="sse_a")
    scope.add_argument("--codes", help="单独复核最多 10 个沪市 A 股代码")
    parser.add_argument("--backfill-annual", action="store_true", help="重新核对全市场近十一年的年报")
    parser.add_argument("--start", type=date.fromisoformat)
    parser.add_argument("--end", type=date.fromisoformat)
    parser.add_argument("--target-day", type=date.fromisoformat, help="要求来源返回的已收盘交易日")
    parser.add_argument("--phase", choices=("close", "late", "manual"), default="manual")
    args = parser.parse_args()
    codes = list(dict.fromkeys(args.codes.split(","))) if args.codes is not None else list(PILOT)
    if len(codes) > 10 or not all(re.fullmatch(r"(600|601|603|605|688)[0-9]{3}", c) for c in codes):
        parser.error("预期 1 至 10 个以逗号分隔的沪市 A 股代码")
    now = datetime.now(SHANGHAI)
    limit = now.date() if now.hour >= 15 else now.date() - timedelta(days=1)
    end = args.end or args.target_day or limit
    start = args.start or end - timedelta(days=1826)
    refresh = Refresh(args.phase, args.target_day.isoformat() if args.target_day else "")
    args.output.mkdir(parents=True, exist_ok=True)
    if (args.output / "manifest.json").exists():
        parser.error("已有完成批次，请使用新的输出目录")
    result = args.output / "refresh-result.json"
    try:
        if end > limit or start > end or (args.target_day and args.target_day != end):
            raise ValueError("区间无效、与目标日不符或当日尚未收盘")
        if args.codes is None and args.universe == "sse_a":
            if args.start:
                parser.error("--start 仅用于单独复核和试点。全市场从当日快照开始累积行情")
            from .bulk import collect_market
            collect_market(args.output, end, args.previous, backfill=args.backfill_annual,
                           refresh=refresh)
        else:
            refresh.source("试点行情与财报")
            collect(args.output, codes, start, end, args.previous, refresh=refresh)
            refresh.source("试点行情与财报", "success", len(codes))
    except ERRORS as exc:
        failure = refresh.report(exc)
        write_json(result, failure)
        print("采集失败，未发布：", failure["message"], type(exc).__name__, file=sys.stderr)
        return 1
    write_json(result, refresh.report())
    return 0


if __name__ == "__main__":
    sys.exit(main())
