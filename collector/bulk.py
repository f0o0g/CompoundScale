"""Paginated original statement lines for the Shanghai A-share universe."""
from datetime import date
import json
from pathlib import Path
import re
from urllib.parse import urlencode

from .__main__ import (ANNUAL, BASE, TABLES, PILOT, Downloads, accounts, annual_accounts,
                       capital, day, digest, earnings_accounts, index_snapshot, reports,
                       verified, write_json)
from .universe import CLOSE_API, DAILY_API, LIST_PAGE, snapshot
from .refresh import InvalidSource, changes
from .provenance import inherit_originals, original_files, protect_verified

RANGE = '(SECURITY_CODE>="600000")(SECURITY_CODE<"689000")'
INCOME, BALANCE, FLOW = "FINANCE_GINCOME", "FINANCE_GBALANCE", "FINANCE_GCASHFLOW"
CAPITAL, BONUS = "EH_EQUITY", "BONUS"


def progress(client, message):
    print(message, flush=True)
    state = {"progress": message}
    refresh = getattr(client, "refresh", None)
    if refresh:
        state.update(sources=list(refresh.sources.values()), actual_date=refresh.actual_date)
    write_json(client.folder / "status.json", state)


def fetch_table(client, key, start_year, until_year=None, *, annual=False, sector="G", codes=None):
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
    scope = RANGE if codes is None else '(SECURITY_CODE in (' + ','.join(f'"{c}"' for c in codes) + '))'
    where = scope + f"({stamp}>='{start_year}-01-01')"
    if until_year:
        where += f"({stamp}<'{until_year}-01-01')"
    if annual:
        where += '(REPORT_TYPE="年报")'
    name = {CAPITAL: "股本", BONUS: "派息记录", INCOME: "利润表", BALANCE: "资产负债表", FLOW: "现金流量表"}[key]
    desc = {"G": "", "B": "银行", "S": "证券", "I": "保险"}[sector] + name
    if annual:
        desc += " · 年报"
    refresh = getattr(client, "refresh", None)
    if refresh:
        refresh.source(name, message=desc)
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
            # A targeted group may have no distributions or financial-sector
            # stocks. An empty full-market response must still stop a refresh.
            if codes is not None and page == 1 and result and result.get("count") == 0:
                return {}
            raise ValueError(f"{desc} 未返回数据")
        if page == 1:
            pages, count = result["pages"], result["count"]
            if not 1 <= pages <= 500 or count <= 0:
                raise ValueError(f"{desc} 分页异常")
        if pages != result["pages"] or count != result["count"]:
            raise InvalidSource(f"{desc} 第 {page} 页记录总数变化，请重新采集")
        if page == 1 or page % 5 == 0 or page == pages:
            progress(client, f"{desc} {page}/{pages} 页")
        for row in result["data"]:
            code = row["SECURITY_CODE"]
            if not ("600000" <= code < "689000") or code < last or (codes is not None and code not in codes):
                raise ValueError(f"{desc} 证券序号异常或分页重叠")
            last = code
            if not expected.issubset(row):
                raise InvalidSource(f"{desc} 第 {page} 页缺少必要字段")
            identity = (code, row[stamp], row["NOTICE_DATE"], row.get("REPORT_DATE"))
            if identity in identities:
                raise ValueError(f"{desc} 同一证券记录重复，请重新采集")
            identities.add(identity)
            rows.setdefault(code, []).append(row)
            seen += 1
        if page == pages:
            if seen != count:
                raise InvalidSource(f"{desc} 分页记录数不匹配")
            if refresh:
                refresh.source(name, "success", len(rows), desc)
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
    out[FLOW] = fetch_table(client, FLOW, first, annual=True)
    # Income includes financial companies, but the general balance sheet
    # and cash flow tables exclude banks, insurers and securities firms.
    for sector in ("B", "S", "I"):
        for key in (BALANCE, FLOW):
            rows = fetch_table(client, key, first, annual=key == FLOW, sector=sector)
            if backfill:
                prior = fetch_table(client, key, year - 11, first, annual=True, sector=sector)
                for code, records in prior.items():
                    rows.setdefault(code, []).extend(records)
            for code, records in rows.items():
                out[key].setdefault(code, []).extend(records)
    if backfill:
        for key in (INCOME, BALANCE, FLOW):
            older = fetch_table(client, key, year - 11, first, annual=True)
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
    fresh = protect_verified(before, fresh, by)
    history = {(row[by], row["pub"]): row for row in before}
    latest_fresh = {}
    for item in fresh:
        latest_fresh[item[by]] = max(item["pub"], latest_fresh.get(item[by], ""))
    for item in fresh:
        key = item[by], item["pub"]
        if key in history and item != history[key]:
            versions = [v for v in history if v[0] == key[0]]
            latest = max(versions)
            if item["pub"] < latest_fresh[item[by]] or dict(history[latest], pub=item["pub"]) == item or latest[1] >= asof:
                continue
            key, item = (key[0], asof), dict(item, pub=asof)
        history[key] = item
    return [history[k] for k in sorted(history)]


def _match_payouts(code, prior, checked, raw, aliases):
    """Bind vendor report periods to a unique independently reviewed event."""
    def signature(event):
        return event["year"], event["ex"], event.get("per_ten")

    def notice(event):
        return signature(event), event["pub"][:10]

    # A manually supplied ID also owns all its revisions and cancellations.
    # Do not introduce a second copy via the pilot's code/notice-date IDs.
    manual = {notice(e) for e in prior if e.get("verified") and "per_ten" in e}
    checked = [e for e in checked if notice(e) not in manual]
    reviewed = [e for e in prior if e.get("verified") or e.get("cash_a") is not None] + checked
    if not reviewed:
        return prior, checked, raw

    is_period = re.compile(code + r"-period-\d{4}-\d{2}-\d{2}").fullmatch
    ids = {e["id"] for e in reviewed}
    known = {}
    for event in reviewed:
        # A known vendor ID already identifies one specific report period.
        if not is_period(event["id"]) and "per_ten" in event:
            if known.setdefault(notice(event), event["id"]) != event["id"]:
                raise ValueError(f"{code} 同一已核派息对应多个事件编号")

    # Include previously published vendor copies so a later refresh also
    # repairs the duplicate in a new batch without touching old releases.
    candidates = [e for e in [*prior, *raw.values()] if is_period(e["id"]) and e["id"] not in ids]
    for event in candidates:
        target = known.get(notice(event))
        if target and aliases.setdefault(event["id"], target) != target:
            raise ValueError(f"{code} 派息原件与报告期对应不唯一，请核对事件编号")
    if len(set(aliases.values())) != len(aliases):
        raise ValueError(f"{code} 多个报告期对应同一已核派息，请核对事件编号")
    # The first vendor snapshot may already contain only a correction.
    # A shared notice or ex-date is a reason to review, not proof of identity.
    unresolved = [(sig, pub) for (sig, pub), key in known.items() if key not in aliases.values()]
    for event in candidates:
        if event["id"] in aliases:
            continue
        for sig, pub in unresolved:
            if signature(event) == sig:
                raise ValueError(f"{code} 派息日期和金额与原件一致但公告日不符，请核对事件编号")
            year, ex, _ = sig
            if event["year"] == year and (event["ex"] == ex or event["pub"][:10] == pub):
                raise ValueError(f"{code} 派息可能为已核原件的更正，请核对事件编号")

    reviewed_days = {(e["id"], e["pub"][:10]) for e in reviewed}

    def resolve(events):
        for event in events:
            key = event["id"]
            target = aliases.get(key, key)
            if target != key and (target not in ids or key in ids):
                raise ValueError(f"{code} 派息事件编号映射冲突")
            # Keep the verified notice with its exact publication time.
            if (target, event["pub"][:10]) in reviewed_days and not (
                    event.get("verified") or event.get("cash_a") is not None):
                continue
            yield event if target == key else dict(event, id=target)

    return list(resolve(prior)), checked, {(e["id"], e["pub"]): e for e in resolve(raw.values())}


def distributions(code, rows, checked, before, since, asof, *, fill_only=False, aliases=None):
    """A vendor's total shares are not evidence of the dividend-paying base."""
    def identity(report):
        # This table identifies a distribution by its full report period.
        # The ex-date and the amount can both change in a later notice.
        return f"{code}-period-{report}"

    prior = []
    for event in before:
        key = event["id"]
        # Migrate V1.0 vendor IDs without changing independently verified IDs.
        if not event.get("verified") and len(key) == 28 and key.startswith(code + "-") and key[17] == "-":
            event = dict(event, id=identity(day(key[7:17])))
        prior.append(event)
    links = dict(aliases or {})
    previous_ids = {r["id"] for r in prior} | links.keys()
    raw = {}
    for row in rows:
        amount = row["PRETAX_BONUS_RMB"]
        if row["ASSIGN_PROGRESS"] != "实施分配" or not amount or not row["EX_DIVIDEND_DATE"]:
            continue
        ex = day(row["EX_DIVIDEND_DATE"])
        if ex < since:
            continue
        if not row["NOTICE_DATE"] or not row["REPORT_DATE"] or amount < 0:
            raise ValueError(f"{code} 已实施派息日期或金额无效")
        pub, report = day(row["NOTICE_DATE"]), day(row["REPORT_DATE"])
        year = int(report[:4])
        key = identity(report)
        if pub > asof or (ex > asof and key not in previous_ids):
            continue
        if pub >= ex or report > ex:
            raise ValueError(f"{code} 除息日和公告日期顺序异常")
        item = dict(id=key, ex=ex, pub=pub, year=year, per_ten=amount,
                    source=f"https://data.eastmoney.com/yjfp/detail/{code}.html")
        if (key, pub) in raw and raw[key, pub] != item:
            raise ValueError(f"{code} 派息事件冲突")
        raw[key, pub] = item
    prior, checked, raw = _match_payouts(code, prior, checked, raw, links)
    if fill_only:
        # Backfill requests can predate a concurrently completed daily refresh.
        # Only the daily feed can date a silent replacement as a new revision.
        for event in prior:
            raw.pop((event["id"], event["pub"]), None)
    result = merge_versions(prior, [*checked, *raw.values()], "id", asof)
    if aliases is not None:
        aliases.update(links)
    return result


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
        # Old batches used the first missing day as both fields. It is not
        # a confirmed delisting, but an identity change must still stop reuse.
        if (prev.get("delisted") and prev["delisted"] != prev.get("absence_observed")) or (
                prev.get("listed") and prev["listed"] != s["listed"]):
            raise ValueError(f"{code} 重新上市需核对证券身份")
        for key in ("quote_source", "history_error", "index_ranges", "dividend_reviews"):
            if key in prev:
                s.setdefault(key, prev[key])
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
        aliases = dict(prev.get("dividend_aliases", {}))
        s["dividends"] = distributions(code, tables[BONUS].get(code, []), checked,
                                        prev.get("dividends", []), dps_start, asof, aliases=aliases)
        if aliases:
            s["dividend_aliases"] = aliases
        s["dividend_since"], s["dividend_until"] = since, until
        s["dps_since"] = min(prev.get("dps_since") or dps_start, dps_start)
        s["dps_until"] = asof
    history = dict(previous.get("roster_history", {}))
    if history.get(asof, len(stocks)) != len(stocks):
        raise ValueError("同日已发布名单数量变化，需核对交易所记录")
    if previous.get("universe") == "sse_a":
        lost = [c for c in old.values() if not c.get("delisted") and not c.get("absence_observed")]
        if len(lost) > len(stocks) * .02 or (lost and previous["as_of"] == asof):
            raise ValueError("交易所名单异常缩小，需人工核对")
    # A disappearance is an observation, not proof of a precise delisting
    # date. Retain historical prices and all previously visible disclosures.
    history[asof] = len(stocks)
    for item in old.values():
        archived = dict(item)
        if archived.get("delisted") == archived.get("absence_observed"):
            archived["delisted"] = None
        if not archived.get("delisted") and not archived.get("absence_observed"):
            archived["absence_observed"] = asof
        stocks.append(archived)
    return history


def market_evidence(previous, stocks, asof):
    """Only matched exchange snapshots establish a roster or a trading day."""
    rosters = dict(previous.get("rosters", {}))
    if previous.get("universe") == "sse_a":
        # V1.0 preserved the actual latest roster, but only counts before it.
        prior = previous["as_of"]
        members = {s["code"]: s["listed"] for s in previous["securities"]
                   if not s.get("delisted") and not s.get("absence_observed")}
        if prior not in rosters and previous.get("roster_date") == prior and len(members) == previous.get("roster_count"):
            rosters[prior] = dict(source=LIST_PAGE, members=members)
    current = {s["code"]: s["listed"] for s in stocks}
    if asof in rosters and rosters[asof]["members"] != current:
        raise InvalidSource("同日证券身份与已核实名录不符")
    rosters.setdefault(asof, dict(source=LIST_PAGE, members=current))
    calendar = dict(previous.get("calendar", {}))
    dates = set(calendar.get("dates", []))
    sessions = {asof}
    if previous.get("universe") == "sse_a" and previous.get("roster_date") == previous.get("as_of"):
        sessions.add(previous["as_of"])
    if not sessions.issubset(dates):
        source = calendar.get("source", "")
        api = DAILY_API if stocks and stocks[0]["quotes"][-1].get("source") == DAILY_API else CLOSE_API
        if api not in source:
            calendar["source"] = (source + " · " if source else "") + api
    calendar["dates"] = sorted(dates | sessions)
    return rosters, calendar


def add_schedule(folder, prior, asof, calendar):
    """The scheduler knows the sessions missed during downtime, not their quotes."""
    path = folder / "schedule.json"
    if not path.is_file():
        return
    schedule = json.loads(path.read_bytes())
    gaps = schedule["gaps"]
    if not isinstance(gaps, list):
        raise ValueError("补查交易日列表格式错误")
    if not gaps:
        return
    source, start = schedule["source"], prior["as_of"]
    if not isinstance(source, str) or not source.strip():
        raise ValueError("缺少交易日历出处")
    for session in gaps:
        dt = date.fromisoformat(session)
        if dt.isoformat() != session or dt.isoweekday() > 5 or not start < session < asof:
            raise ValueError("补查交易日超出本次更新区间")
    calendar["dates"] = sorted(set(calendar["dates"]).union(gaps))
    if source not in calendar["source"]:
        calendar["source"] += " · " + source


def collect_market(folder, end, previous=None, pause=.5, backfill=False, *, refresh=None):
    folder.mkdir(parents=True, exist_ok=True)
    if (folder / "manifest.json").exists():
        raise ValueError("该目录已有完成批次，请使用新的输出目录")
    prior = previous_batch(previous)
    client = Downloads(folder, pause)
    client.refresh = refresh
    stamp = folder / "trading-day.txt"
    if refresh and refresh.target_day and (refresh.target_day < prior.get("as_of", "")
            or stamp.exists() and stamp.read_text() != refresh.target_day):
        raise ValueError("目标交易日倒退或不能跨交易日复用未完成批次")
    if refresh:
        refresh.source("上交所名录与收盘")
    progress(client, "正在核对上交所主板、科创板和收盘行情")
    reuse = bool(refresh and refresh.target_day == prior.get("as_of") and prior.get("universe") == "sse_a")
    asof, stocks = snapshot(client, end, previous, refresh=refresh, reuse=reuse)
    if refresh:
        refresh.check_date(asof)
    count = len(stocks)
    star = sum(s["code"].startswith("688") for s in stocks)
    if count <= 2000 or star < 500 or count - star < 1500:
        raise InvalidSource("两板股票范围不完整")
    if asof < prior.get("as_of", ""):
        raise ValueError("收盘日早于前次批次")
    if stamp.exists() and stamp.read_text() != asof:
        raise ValueError("不能跨交易日复用未完成批次，请改用新目录")
    stamp.write_text(asof)
    write_json(client.checkpoint, client.index)
    if refresh:
        refresh.counts = dict(priced=0, suspended=0, untraded=0, missing=0)
        for stock in stocks:
            quote = stock["quotes"][-1]
            state = "priced" if quote.get("close") is not None else quote.get("status", "missing")
            refresh.counts[state] += 1
        if refresh.sources["上交所名录与收盘"]["status"] == "running":
            refresh.source("上交所名录与收盘", "success", count)
        refresh.source("东方财富财务与公司行为")
    tables = fetch_inputs(client, asof, backfill=backfill or prior.get("universe") != "sse_a")
    active = {s["code"] for s in stocks}
    for key, name in ((INCOME, "利润表"), (BALANCE, "资产负债表"), (CAPITAL, "股本"),
                      (FLOW, "现金流量表"), (BONUS, "派息记录")):
        covered = len(active.intersection(tables[key]))
        if key != BONUS and covered < count * .85:
            if refresh:
                refresh.source(name, "failed", covered, "覆盖不足 85%")
            raise InvalidSource(f"{name} 覆盖不足 85%，拒绝发布")
        if refresh:
            refresh.source(name, "success", covered)
    if refresh:
        refresh.source("东方财富财务与公司行为", "success")
        refresh.source("原件与披露版本核对")
    progress(client, "核验派息原件和公告版本")
    pilots = [c for c in PILOT if c in active]
    bonus = reports(client, BONUS, pilots, date.fromisoformat(asof)) if pilots else {}
    rosters, calendar = market_evidence(prior, stocks, asof)
    add_schedule(folder, prior, asof, calendar)
    history = assemble(stocks, asof, prior, tables, bonus)
    originals = prior.get("evidence_files", {})
    inherit_originals(previous, folder, originals)
    if refresh:
        refresh.changes, affected = changes(prior, stocks)
        write_json(folder / "disclosure-changes.json", dict(summary=refresh.changes, codes=affected))
        refresh.source("原件与披露版本核对", "success", len(affected), "披露变动证券")
        refresh.source("上证综指成分")
    del tables, prior
    progress(client, "核对指数成分，生成发布清单")
    index_snapshot(client, date.fromisoformat(asof), [s for s in stocks if s["code"] in active])
    if refresh:
        covered = sum(asof in s.get("index_days", {}) for s in stocks if s["code"] in active)
        refresh.source("上证综指成分", "success" if covered == count else "partial", covered,
                       "" if covered == count else "成分表未到齐，保留可核实范围")
    batch = dict(source="上交所证券名录与收盘行情、东方财富公开财报及已核验原件",
                 universe="sse_a", complete=True, roster_date=asof, roster_count=count,
                 roster_history=history, rosters=rosters, calendar=calendar, as_of=asof, securities=stocks,
                 warning="总额股息率限已核实派现金额的公司。每股口径按已实施税前派息计算，未复权。历史修订、部分金融企业报表及 H 股同步报价仍有缺口。")
    if originals:
        batch["evidence_files"] = originals
    write_json(folder / "batch.json", batch)
    checksum = digest((folder / "batch.json").read_bytes())
    files = [dict(path="batch.json", sha256=checksum), *client.index.values(), *original_files(originals)]
    if refresh:
        files.append(dict(path="disclosure-changes.json", sha256=digest((folder / "disclosure-changes.json").read_bytes())))
    if (folder / "schedule.json").is_file():
        files.append(dict(path="schedule.json", sha256=digest((folder / "schedule.json").read_bytes())))
    manifest = dict(batch_id=checksum[:20], from_date=min(s.get("coverage_from", asof) for s in stocks),
                    to_date=asof, codes=[s["code"] for s in stocks], complete=True, files=files,
                    units=dict(amount="CNY", shares="shares", price="CNY/share", volume="shares"))
    write_json(folder / "manifest.json", manifest)
    progress(client, f"{asof} 沪市 A 股 {count} 家，等待 C++ 校验")
    return batch
