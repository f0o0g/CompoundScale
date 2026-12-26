"""Paginated original statement lines for the Shanghai A-share universe."""
from datetime import date
import json
from pathlib import Path
from urllib.parse import urlencode

from .__main__ import (ANNUAL, BASE, TABLES, PILOT, Downloads, accounts, annual_accounts,
                       capital, day, digest, earnings_accounts, index_snapshot, reports,
                       verified, write_json)
from .universe import snapshot

RANGE = '(SECURITY_CODE>="600000")(SECURITY_CODE<"689000")'
INCOME, BALANCE, FLOW = "FINANCE_GINCOME", "FINANCE_GBALANCE", "FINANCE_GCASHFLOW"
CAPITAL, BONUS = "EH_EQUITY", "BONUS"


def progress(client, message):
    print(message, flush=True)
    write_json(client.folder / "status.json", {"progress": message})


def fetch_table(client, key, start_year, until_year=None, *, annual=False, sector="G"):
    # Ask for raw line items only. Pagination is by security, date and
    # publication date, never by a fluctuating live price or a valuation.
    report = "RPT_SHAREBONUS_DET" if key == BONUS else "RPT_F10_" + key
    stamp = {CAPITAL: "END_DATE", BONUS: "EX_DIVIDEND_DATE"}.get(key, "REPORT_DATE")
    columns = TABLES.get(key, "SECURITY_CODE,REPORT_DATE,NOTICE_DATE,UPDATE_DATE,CURRENCY").split(",")
    columns.extend(ANNUAL.get(key, {}).values())
    if sector != "G":
        report = report.replace("FINANCE_G", "FINANCE_" + sector)
        omit = {"SHORT_LOAN", "MONETARYFUNDS", "TOTAL_CURRENT_ASSETS", "NONCURRENT_LIAB_1YEAR",
                "LONG_LOAN", "ACCOUNTS_RECE", "INVENTORY", "TOTAL_CURRENT_LIAB", "SHORT_BOND_PAYABLE"}
        columns = [c for c in columns if c not in omit]
    where = RANGE + f"({stamp}>='{start_year}-01-01')"
    if until_year:
        where += f"({stamp}<'{until_year}-01-01')"
    if annual:
        where += '(REPORT_TYPE="年报")'
    desc = {CAPITAL: "股本", BONUS: "除息事件", INCOME: "利润表", BALANCE: "资产负债表", FLOW: "现金流量表"}[key]
    desc = {"G": "", "B": "银行", "S": "证券", "I": "保险"}[sector] + desc
    if annual:
        desc += " · 年报"
    params = dict(reportName=report, columns=",".join(dict.fromkeys(columns)),
                  filter=where, pageSize=5000 if key == CAPITAL else 500,
                  sortColumns=f"SECURITY_CODE,{stamp},NOTICE_DATE", sortTypes="1,-1,-1")
    rows = {}
    expected = set(columns)
    identities = set()
    pages = count = seen = 0
    last = ""
    for page in range(1, 501):
        url = BASE + urlencode(dict(params, pageNumber=page))
        result = client.get(url)["result"]
        if not result or not result.get("data"):
            raise ValueError(f"{desc} 未返回数据")
        if page == 1:
            pages, count = result["pages"], result["count"]
            if not 1 <= pages <= 500 or count <= 0:
                raise ValueError(f"{desc} 分页异常")
        if pages != result["pages"] or count != result["count"]:
            raise ValueError(f"{desc} 采集时记录数变化，请重新采集")
        if page == 1 or page % 5 == 0 or page == pages:
            progress(client, f"{desc} {page}/{pages} 页")
        for row in result["data"]:
            code = row["SECURITY_CODE"]
            if not ("600000" <= code < "689000") or code < last:
                raise ValueError(f"{desc} 证券序号异常或分页重叠")
            last = code
            if not expected.issubset(row):
                raise ValueError(f"{desc} 缺少必要字段")
            identity = (code, row[stamp], row["NOTICE_DATE"], row.get("REPORT_DATE"))
            if identity in identities:
                raise ValueError(f"{desc} 同一证券记录重复，请重新采集")
            identities.add(identity)
            rows.setdefault(code, []).append(row)
            seen += 1
        if page == pages:
            if seen != count:
                raise ValueError(f"{desc} 分页记录数不匹配")
            return rows
    raise ValueError(f"{desc} 分页超出限制")


def fetch_inputs(client, asof, *, backfill=False):
    year = date.fromisoformat(asof).year
    # Last year, current cumulative quarter and prior-year comparison.
    # Older annuals are retained locally on subsequent daily runs.
    first = year - (2 if date.fromisoformat(asof).month <= 4 else 1)
    out = {key: fetch_table(client, key, first) for key in (INCOME, BALANCE)}
    out[CAPITAL] = fetch_table(client, CAPITAL, 1990)
    out[BONUS] = fetch_table(client, BONUS, year - 2)
    out[FLOW] = fetch_table(client, FLOW, year - 1, annual=True)
    # Income includes financial companies, but the general balance sheet
    # and cash flow tables exclude banks, insurers and securities firms.
    for sector in ("B", "S", "I"):
        for key in (BALANCE, FLOW):
            rows = fetch_table(client, key, year - 1 if key == FLOW else first,
                               annual=key == FLOW, sector=sector)
            if backfill:
                prior = fetch_table(client, key, year - 11, year - 1 if key == FLOW else first,
                                    annual=True, sector=sector)
                for code, records in prior.items():
                    rows.setdefault(code, []).extend(records)
            for code, records in rows.items():
                out[key].setdefault(code, []).extend(records)
    if backfill:
        for key in (INCOME, BALANCE, FLOW):
            older = fetch_table(client, key, year - 11, year - 1 if key == FLOW else first, annual=True)
            for code, rows in older.items():
                out[key].setdefault(code, []).extend(rows)
    return out


def previous_batch(path):
    if not path:
        return {}
    raw = (path / "batch.json").read_bytes()
    manifest = json.loads((path / "manifest.json").read_bytes())
    hashes = {f["path"]: f["sha256"] for f in manifest["files"]}
    if not manifest["complete"] or digest(raw) != hashes["batch.json"]:
        raise ValueError("前次批次校验失败")
    batch = json.loads(raw)
    if not batch.get("complete"):
        raise ValueError("前次批次未完成")
    return batch


def merge_versions(before, fresh, by, asof):
    """Keep previously observed disclosures. Never backdate silent replacements."""
    history = {(row[by], row["pub"]): row for row in before}
    for item in fresh:
        key = item[by], item["pub"]
        if key in history and item != history[key]:
            versions = [v for v in history if v[0] == key[0]]
            latest = max(versions)
            if dict(history[latest], pub=item["pub"]) == item or latest[1] >= asof:
                continue
            key, item = (key[0], asof), dict(item, pub=asof)
        history[key] = item
    return [history[k] for k in sorted(history)]


def distributions(code, rows, checked, before, since, asof):
    """A vendor's total shares are not evidence of the dividend-paying base."""
    known = {(r["ex"], r["year"], r["per_ten"]) for r in checked if "per_ten" in r}
    raw = {}
    for row in rows:
        amount = row["PRETAX_BONUS_RMB"]
        if row["ASSIGN_PROGRESS"] != "实施分配" or not amount or not row["EX_DIVIDEND_DATE"]:
            continue
        ex = day(row["EX_DIVIDEND_DATE"])
        if ex > asof or ex < since:
            continue
        if not row["NOTICE_DATE"] or not row["REPORT_DATE"] or amount < 0:
            raise ValueError(f"{code} 已实施派息日期或金额无效")
        pub, report = day(row["NOTICE_DATE"]), day(row["REPORT_DATE"])
        year = int(report[:4])
        if (ex, year, amount) in known:
            continue
        if pub >= ex or report > ex:
            raise ValueError(f"{code} 除息日和公告日期顺序异常")
        # More than one fiscal period can be distributed on a single ex-date.
        identity = f"{code}-{report}-{ex}"
        item = dict(id=identity, ex=ex, pub=pub, year=year, per_ten=amount,
                    source=f"https://data.eastmoney.com/yjfp/detail/{code}.html")
        if identity in raw and raw[identity] != item:
            raise ValueError(f"{code} 派息事件冲突")
        raw[identity] = item
    prior = [event for event in before
             if not (event["ex"] >= since and (event["ex"], event["year"], event.get("per_ten")) in known)]
    return merge_versions(prior, [*checked, *raw.values()], "id", asof)


def share_records(rows, code, asof):
    # Preserve B/other share classes. Whole-firm pricing in C++ stays strict
    # when A + H does not reconcile to the total.
    result = capital(rows, code, asof)
    for r in rows:
        a, total = r["TOTAL_A_SHARES"], r["TOTAL_SHARES"]
        h = (r["H_FREE_SHARE"] or 0) + (r["LIMITED_H_SHARES"] or 0)
        if not a or not total or total <= a + h or not r["END_DATE"] or not r["NOTICE_DATE"]:
            continue
        dt, pub = day(r["END_DATE"]), day(r["NOTICE_DATE"])
        if max(dt, pub) <= asof:
            result.append(dict(date=dt, pub=pub, total=total, a=a, h=h, other=total-a-h,
                               source=f"https://data.eastmoney.com/gworden/{code}.html"))
    return result


def assemble(stocks, asof, previous, tables, pilot_bonus):
    old = {s["code"]: s for s in previous.get("securities", [])}
    if previous.get("as_of", "") > asof:
        raise ValueError("新行情早于已发布批次")
    if len({s["code"] for s in stocks}) != len(stocks):
        raise ValueError("新行情存在重复证券")
    dps_start = f"{int(asof[:4])-2}-01-01"
    notes = json.loads((Path(__file__).resolve().parents[1] / "samples/restricted_cash.json").read_bytes())
    for s in stocks:
        code = s["code"]
        prev = old.pop(code, {})
        if prev.get("delisted"):
            raise ValueError(f"{code} 重新上市需核对证券身份")
        quotes = {q["date"]: q for q in prev.get("quotes", [])}
        for quote in s["quotes"]:
            if quote["date"] != asof:
                raise ValueError(f"{code} 新行情日期与快照不一致")
            quotes[quote["date"]] = quote
        s["quotes"] = [quotes[k] for k in sorted(quotes)]
        s["coverage_from"] = prev.get("coverage_from") or min(quotes, default=asof)
        s["delisted"] = None
        s["index_days"] = dict(prev.get("index_days", {}))
        income = tables[INCOME].get(code, [])
        balance = tables[BALANCE].get(code, [])
        filings = accounts(income, balance, code, asof)
        checked, since, until = [], "", ""
        if code in PILOT:
            filings, checked, since, until = verified(code, filings, asof, pilot_bonus[code])
        s["filings"] = merge_versions(prev.get("filings", []), filings, "period", asof)
        s["shares"] = merge_versions(prev.get("shares", []),
            share_records(tables[CAPITAL].get(code, []), code, asof), "date", asof)
        s["has_h"] = any(r.get("h") for r in s["shares"])
        s["earnings"] = earnings_accounts(income, code, asof, prev.get("earnings", []))
        annual = {key: {code: tables[key].get(code, [])} for key in ANNUAL}
        s["financials"] = annual_accounts(annual, code, asof, prev.get("financials", []))
        s["cash_notes"] = [n for n in notes.get(code, []) if n["pub"] <= asof]
        s["dividends"] = distributions(code, tables[BONUS].get(code, []), checked,
                                        prev.get("dividends", []), dps_start, asof)
        s["dividend_since"], s["dividend_until"] = since, until
        s["dps_since"] = min(prev.get("dps_since") or dps_start, dps_start)
        s["dps_until"] = asof
    history = dict(previous.get("roster_history", {}))
    if history.get(asof, len(stocks)) != len(stocks):
        raise ValueError("同日已发布名单数量变化，需核对交易所记录")
    if previous.get("universe") == "sse_a":
        lost = [c for c in old.values() if not c.get("delisted")]
        if len(lost) > len(stocks) * .02 or (lost and previous["as_of"] == asof):
            raise ValueError("交易所名单异常缩小，需人工核对")
    # A disappearance is an observation, not proof of a precise delisting
    # date. Retain historical prices and all previously visible disclosures.
    history[asof] = len(stocks)
    for archived in old.values():
        if not archived.get("delisted"):
            archived["delisted"] = archived["absence_observed"] = asof
        stocks.append(archived)
    return history


def collect_market(folder, end, previous=None, pause=.5, backfill=False):
    folder.mkdir(parents=True, exist_ok=True)
    if (folder / "manifest.json").exists():
        raise ValueError("该目录已有完成批次，请使用新的输出目录")
    prior = previous_batch(previous)
    client = Downloads(folder, pause)
    progress(client, "正在核对上交所主板、科创板和收盘行情")
    asof, stocks = snapshot(client, end, previous)
    count = len(stocks)
    star = sum(s["code"].startswith("688") for s in stocks)
    if count <= 2000 or star < 500 or count - star < 1500:
        raise ValueError("两板股票范围不完整")
    if asof < prior.get("as_of", ""):
        raise ValueError("收盘日早于前次批次")
    stamp = folder / "trading-day.txt"
    if stamp.exists() and stamp.read_text() != asof:
        raise ValueError("不能跨交易日复用未完成批次，请改用新目录")
    stamp.write_text(asof)
    write_json(client.checkpoint, client.index)
    tables = fetch_inputs(client, asof, backfill=backfill or prior.get("universe") != "sse_a")
    active = {s["code"] for s in stocks}
    for key in (INCOME, BALANCE, CAPITAL, FLOW):
        if len(active.intersection(tables[key])) < count * .85:
            raise ValueError(f"{key} 财务数据大面积缺失，拒绝发布")
    progress(client, "核验派息原件和公告版本")
    pilots = [c for c in PILOT if c in active]
    bonus = reports(client, BONUS, pilots, date.fromisoformat(asof)) if pilots else {}
    history = assemble(stocks, asof, prior, tables, bonus)
    del tables, prior
    progress(client, "核对指数成分，生成发布清单")
    index_snapshot(client, end, stocks)
    batch = dict(source="上交所证券名录与收盘行情、东方财富公开财报及已核验原件",
                 universe="sse_a", complete=True, roster_date=asof, roster_count=count,
                 roster_history=history, as_of=asof, securities=stocks,
                 warning="总额股息率限已核实派现金额的公司。每股口径按已实施税前派息计算，未复权。历史修订、部分金融企业报表及 H 股同步报价仍有缺口。")
    write_json(folder / "batch.json", batch)
    checksum = digest((folder / "batch.json").read_bytes())
    files = [dict(path="batch.json", sha256=checksum), *client.index.values()]
    manifest = dict(batch_id=checksum[:20], from_date=min(s.get("coverage_from", asof) for s in stocks),
                    to_date=asof, codes=[s["code"] for s in stocks], complete=True, files=files,
                    units=dict(amount="CNY", shares="shares", price="CNY/share"))
    write_json(folder / "manifest.json", manifest)
    progress(client, f"{asof} 沪市 A 股 {count} 家，等待 C++ 校验")
    return batch
