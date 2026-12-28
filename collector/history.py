"""Download public history into a job directory, then merge offline with the current release."""
import argparse
from collections import defaultdict
from datetime import date
import json
from pathlib import Path
import re
import sys

from .__main__ import ANNUAL, Downloads, accounts, annual_accounts, digest, earnings_accounts, write_json
from .bulk import BALANCE, BONUS, CAPITAL, FLOW, INCOME, distributions, fetch_table, share_records
from .history_prices import PriceArchive
from .history_events import apply_suspensions, suspension_url, suspensions
from .universe import _fetch
from .provenance import inherit_originals, original_files, protect_verified

ERRORS = (KeyError, IndexError, TypeError, OSError, ValueError, OverflowError)


class Paused(Exception):
    pass


class HistoryInputs(Downloads):
    def get(self, url):
        if (self.folder / "pause").exists():
            raise Paused()
        return super().get(url)


def _reason(exc):
    return str(exc)[:90] if isinstance(exc, ValueError) else type(exc).__name__


def _tables(client, codes, first):
    # Fetch the comparison years as well as the requested interval. Retrieve
    # earlier capital changes so there is a baseline at the start of the window.
    tables, errors = {}, []
    for key in (INCOME, BALANCE, FLOW, CAPITAL, BONUS):
        try:
            rows = fetch_table(client, key, 1990 if key == CAPITAL else first,
                               annual=key == FLOW, codes=codes)
        except ERRORS as exc:
            errors.append(key + " " + _reason(exc))
            rows = {}
        if key in (BALANCE, FLOW):
            for sector in ("B", "S", "I"):
                absent = [c for c in codes if c not in rows]
                if not absent:
                    break
                try:
                    rows.update(fetch_table(client, key, first, annual=key == FLOW,
                                            codes=absent, sector=sector))
                except ERRORS:
                    # A targeted query can be empty for this industry. Continue
                    # looking in the other tables and keep successful rows.
                    continue
        tables[key] = rows
    return tables, errors


def _status(folder, done, failed, message, usable=False):
    write_json(folder / "history-status.json", dict(done=done, failed=failed, progress=message, usable=usable))


def download(folder, request):
    """Reopening the same job reuses checksum-verified price windows and report pages."""
    start, end, tasks = request["start"], request["end"], request["tasks"]
    if not tasks or not all(re.fullmatch(r"(?:600|601|603|605|688)[0-9]{3}", c) for c in tasks):
        raise ValueError("历史补采证券范围错误")
    if not "1990-01-01" <= start <= end <= request["as_of"]:
        raise ValueError("历史补采日期错误")
    def paused():
        return (folder / "pause").exists()
    if paused():
        return
    archive = PriceArchive(folder, request["as_of"])
    client = HistoryInputs(folder, .5)
    # The latest usable quarter may itself be a year old when the provider
    # only publishes a revised version. Retrieve its prior-year comparison.
    first = max(1990, date.fromisoformat(start).year - 3)
    codes = sorted(tasks)
    files, groups = [], []
    done = failed = 0
    calendar = None
    _status(folder, 0, 0, "核对上证综指交易日")
    try:
        meta, rows = archive.calendar(start)
        sessions = [d for d, q in rows.items() if start <= d <= end and q["close"] is not None]
        if sessions:
            calendar = dict(dates=sessions, source=meta["url"])
            files.append(meta)
    except ERRORS:
        # Do not fabricate dates when the independent benchmark is unavailable.
        pass

    # Fetch only the years in which the independent calendar exposes a gap,
    # at most once per year and job. A provider outage is not proof of a halt.
    by_year = defaultdict(list)
    for day in calendar["dates"] if calendar else ():
        by_year[int(day[:4])].append(day)
    events = defaultdict(dict)
    observed = set()

    def check_halts(code, quotes):
        since = max(start, tasks[code])
        for year, sessions in by_year.items():
            if year in observed or not any(d >= since and d not in quotes for d in sessions):
                continue
            if paused():
                raise Paused()
            url = suspension_url(year)
            observed.add(year)
            try:
                confirmed = suspensions(_fetch(client, url), year, sessions)
            except ERRORS:
                continue
            for symbol, days in confirmed.items():
                events[symbol].update({day: url for day in days})
        apply_suspensions(quotes, events[code], since, end)

    for offset in range(0, len(codes), 50):
        if paused():
            return
        subset = codes[offset:offset+50]
        _status(folder, done, failed, f"核对 {subset[0]} 等 {len(subset)} 家公司的历史披露")
        tables, warnings = _tables(client, subset, first)
        entries = {}

        def report(code, item, quotes, reason):
            nonlocal done, failed
            if item:
                check_halts(code, quotes)
            selected = [quotes[d] for d in sorted(quotes) if max(tasks[code], start) <= d <= end]
            problems = list(warnings)
            if item:
                files.append(item)
            if reason or not selected:
                problems.append(reason or "区间内未取得日线")
            if not tables.get(INCOME, {}).get(code) or not tables.get(BALANCE, {}).get(code):
                problems.append("未取得完整利润表和资产负债表")
            if not tables.get(CAPITAL, {}).get(code):
                problems.append("未取得股本记录")
            entries[code] = dict(quotes=selected, source=item["url"] if item else "", errors=problems)
            done += 1
            failed += bool(problems)
            _status(folder, done, failed, f"历史日线 {code} · {done}/{len(codes)}")

        archive.run([(code, max(tasks[code], start)) for code in subset], report, paused)
        if paused():
            return
        if len(entries) != len(subset):
            raise ValueError("补采区间未完成")
        part = folder / f"group-{offset}.json"
        write_json(part, dict(tables=tables, entries=entries))
        groups.append(dict(path=part.name, sha256=digest(part.read_bytes())))
    write_json(folder / "download.json", dict(groups=groups, files=files + list(client.index.values()),
                                               calendar=calendar, first=first))


def _fill(old, fresh, by):
    """A backfill must never replace a disclosure already in the latest release."""
    versions = {(r[by], r["pub"]): r for r in old}
    for r in protect_verified(old, fresh, by):
        versions.setdefault((r[by], r["pub"]), r)
    return [versions[k] for k in sorted(versions)]


def _statements(stock, tables, first, asof):
    code = stock["code"]
    income = tables.get(INCOME, {}).get(code, [])
    balance = tables.get(BALANCE, {}).get(code, [])
    capital = tables.get(CAPITAL, {}).get(code, [])
    if income or balance:
        filings = accounts(income, balance, code, asof)
        if code == "600900":
            # Preserve the pilot's verified timestamps, including after-close
            # disclosures which a date-only vendor feed cannot reconstruct.
            verified = {f["period"] for f in stock["filings"]
                        if "cninfo.com.cn/" in f.get("source", "")}
            filings = [f for f in filings if f["period"] not in verified]
        stock["filings"] = _fill(stock["filings"], filings, "period")
        earnings = earnings_accounts(income, code, asof, [])
        stock["earnings"] = _fill(stock.get("earnings", []), earnings, "period")
        yearly = {k: {code: tables.get(k, {}).get(code, [])} for k in ANNUAL}
        annual = annual_accounts(yearly, code, asof, [])
        stock["financials"] = _fill(stock.get("financials", []), annual, "period")
    if capital:
        stock["shares"] = _fill(stock["shares"], share_records(capital, code, asof), "date")
        stock["has_h"] = stock.get("has_h", False) or any(r.get("h") for r in stock["shares"])
    if code in tables.get(BONUS, {}):
        since = f"{first}-01-01"
        aliases = dict(stock.get("dividend_aliases", {}))
        events = distributions(code, tables[BONUS][code], [], stock["dividends"], since, asof,
                               fill_only=True, aliases=aliases)
        if aliases:
            stock["dividend_aliases"] = aliases
        stock["dividends"] = events
        stock["dps_since"] = min(stock.get("dps_since") or since, since)
        stock["dps_until"] = max(stock.get("dps_until") or asof, asof)
    return any(t.get(code) for t in tables.values())


def _prices(batch, stock, entry, request):
    prices = {q["date"]: q for q in stock["quotes"]}
    code = stock["code"]
    until = min(stock.get("delisted") or "9999-12-31", stock.get("absence_observed") or "9999-12-31")
    count = 0
    for q in entry["quotes"]:
        day = q["date"]
        if not request["start"] <= day <= request["end"] or not stock["listed"] <= day < until:
            continue
        roster = batch.get("rosters", {}).get(day)
        if roster and roster["members"].get(code) != stock["listed"]:
            continue
        count += 1
        # The daily close (including a suspension or a zero-volume record)
        # and all previously captured prices take precedence over a late retry.
        old = prices.get(day)
        if day == batch["as_of"] or (old and (old["close"] is not None or old.get("status") in ("suspended","untraded"))):
            continue
        prices[day] = q
        stock.setdefault("quote_source", entry["source"])
    if prices:
        stock["quotes"] = [prices[d] for d in sorted(prices)]
        stock["coverage_from"] = min(stock.get("coverage_from") or min(prices), min(prices))
    return count


def _remaining_gaps(stock, dates, rosters):
    """Count missing sessions after merging, respecting verified exits and existing quotes."""
    until = min(stock.get("delisted") or "9999-12-31", stock.get("absence_observed") or "9999-12-31")
    known = {q["date"] for q in stock["quotes"]
             if q["close"] is not None or q.get("status") in ("suspended", "untraded")}
    return [d for d in dates if stock["listed"] <= d < until and d not in known and
            (d not in rosters or rosters[d]["members"].get(stock["code"]) == stock["listed"])]


def merge(folder, request, previous=None):
    # The application supplies this base under the daily publication lock.
    # No network access is allowed during this step.
    batch = json.loads((folder / "base.json").read_bytes())
    if batch.get("universe") != "sse_a" or batch["as_of"] < request["as_of"]:
        raise ValueError("基础发布版本已失效")
    stocks = {s["code"]: s for s in batch["securities"]}
    data = json.loads((folder / "download.json").read_bytes())
    calendar = data["calendar"]
    if calendar:
        current = batch.setdefault("calendar", calendar)
        current["dates"] = sorted(set(current["dates"]) | set(calendar["dates"]))
        if calendar["source"] not in current["source"]:
            current["source"] += " · " + calendar["source"]
    sessions = [d for d in batch.get("calendar", {}).get("dates", [])
                if request["start"] <= d <= request["end"]]
    seen = set()
    failed, usable, reason = 0, False, ""
    for part in data["groups"]:
        path = part["path"]
        if not re.fullmatch(r"group-[0-9]+\.json", path):
            raise ValueError("历史分组文件名无效")
        raw = (folder / path).read_bytes()
        if digest(raw) != part["sha256"]:
            raise ValueError("历史分组文件校验失败")
        group = json.loads(raw)
        for code, entry in group["entries"].items():
            stock = stocks[code]
            if code in seen or stock["listed"] != request["tasks"][code]:
                raise ValueError("证券身份变化或重复，请重新核对")
            seen.add(code)
            prices = _prices(batch, stock, entry, request)
            statements = _statements(stock, group["tables"], data["first"], request["as_of"])
            usable |= bool(prices or statements)
            errors = list(entry["errors"])
            gaps = _remaining_gaps(stock, sessions, batch.get("rosters", {}))
            if gaps:
                errors.append(f"仍缺 {len(gaps)} 个交易日，首日 {gaps[0]}")
            if errors:
                reason = "、".join(errors)[:220]
                stock["history_error"] = reason
                failed += 1
            else:
                stock.pop("history_error", None)
    if seen != set(request["tasks"]):
        raise ValueError("历史补采范围不完整")
    message = f"已处理 {len(seen)} 家，异常 {failed} 家"
    if reason:
        message += " · " + reason
    if not calendar:
        message += " · 未新增独立交易日历"
    _status(folder, len(seen), failed, message, usable)
    if not usable:
        return
    originals = batch.get("evidence_files", {})
    inherit_originals(previous, folder, originals)
    write_json(folder / "batch.json", batch)
    checksum = digest((folder / "batch.json").read_bytes())
    files = [dict(path="batch.json", sha256=checksum), *data["files"], *original_files(originals)]
    write_json(folder / "manifest.json", dict(complete=True, batch_id=checksum[:20], codes=list(stocks),
        from_date=min(s.get("coverage_from", batch["as_of"]) for s in stocks.values()), to_date=batch["as_of"],
        files=files, units=dict(amount="CNY", shares="shares", price="CNY/share")))


def main():
    parser = argparse.ArgumentParser(description="沪市历史补采")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--merge", action="store_true")
    parser.add_argument("--previous", type=Path, help="合并时保留当前发布的已核验原件")
    args = parser.parse_args()
    try:
        request = json.loads((args.output / "request.json").read_bytes())
        if args.merge:
            merge(args.output, request, args.previous)
        else:
            download(args.output, request)
    except Paused:
        return 0
    except ERRORS as exc:
        print("历史补采失败", _reason(exc), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
