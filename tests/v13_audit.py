"""Read-only offline validation of V1.3 sample groups. No API or database access."""
import argparse
from collections import Counter, defaultdict
import csv
from decimal import Decimal, ROUND_HALF_UP
from hashlib import sha256
import json
from pathlib import Path
import sys
from urllib.parse import parse_qs, urlsplit

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from collector.__main__ import ANNUAL, EARNINGS
from collector.history_audit import audit as exchange_audit

DEFAULT_BATCH = ROOT / ".var/instance/batches/v11-history-complete"
DEFAULT_WAVES = ROOT / ".var/v11-work/waves.json"


def read(path):
    return json.loads(path.read_bytes(), parse_float=Decimal)


def evidence(folder, manifest):
    """Index source fields, ignoring overlapping requests but rejecting conflicts."""
    facts = defaultdict(lambda: defaultdict(dict))
    capital, payouts = defaultdict(set), defaultdict(set)
    pages = 0
    for f in manifest["files"]:
        query = parse_qs(urlsplit(f.get("url", "")).query)
        report = query.get("reportName", [""])[0]
        if not report:
            continue
        pages += 1
        for r in read(folder / f["path"])["result"]["data"]:
            code = r["SECURITY_CODE"]
            if not r.get("NOTICE_DATE"):
                continue
            pub = r["NOTICE_DATE"][:10]
            if report == "RPT_F10_EH_EQUITY":
                if r.get("END_DATE"):
                    h = (r["H_FREE_SHARE"] or 0) + (r["LIMITED_H_SHARES"] or 0)
                    capital[code].add((r["END_DATE"][:10], pub, r["TOTAL_SHARES"], r["TOTAL_A_SHARES"], h))
                continue
            if report == "RPT_SHAREBONUS_DET":
                if (r.get("EX_DIVIDEND_DATE") and r.get("REPORT_DATE") and r["PRETAX_BONUS_RMB"]
                        and r["ASSIGN_PROGRESS"] == "实施分配"):
                    payouts[code].add((r["REPORT_DATE"][:10], pub, r["EX_DIVIDEND_DATE"][:10],
                                       r["PRETAX_BONUS_RMB"]))
                continue
            if r["CURRENCY"] != "CNY":
                continue
            period = r["REPORT_DATE"][:10]
            stamp = max(pub, (r.get("UPDATE_DATE") or "")[:10])
            if not period <= stamp <= manifest["to_date"]:
                continue
            table = next(t for t in ANNUAL if report.endswith(t.removeprefix("FINANCE_G")))
            update = facts[code, period][stamp]
            fields = {key: r.get(source) for key, source in ANNUAL[table].items()}
            if "equity" in fields:
                other = any(r.get(k) for k in ("OTHER_EQUITY_TOOL", "PREFERRED_SHARES", "PERPETUAL_BOND"))
                fields["common_equity"] = None if other else fields["equity"]
            if any(k in update and update[k] != val for k, val in fields.items()):
                raise ValueError(f"{code} {period} {stamp} 的来源表页在同一时点冲突")
            update.update(fields)
    return facts, capital, payouts, pages


def compare_report(row, table, versions):
    """Use only observations available by this version's date, with no future fallback."""
    state = {}
    stamp = row["pub"][:10]
    if stamp not in versions:
        return False
    for dt in sorted(versions):
        if dt <= stamp:
            state.update(versions[dt])
    if table == "filings":
        return (row["profit"], row["equity"]) == (state.get("profit"), state.get("common_equity"))
    names = EARNINGS.keys() if table == "earnings" else {field for group in ANNUAL.values() for field in group}
    return all(row.get(k) == state.get(k) for k in names)


def audit_stock(s, evidence_index, notices, official, gaps):
    code = s["code"]
    facts, capital, payouts, _ = evidence_index
    count = Counter(companies=1, ah=int(s.get("has_h", False)), retired=int(bool(s.get("delisted"))))
    count["halt_days"] = sum(q.get("status") == "suspended" for q in s["quotes"])
    count["halt_stocks"] = int(count["halt_days"] > 0)

    def gap(kind, item, reason, amount=""):
        gaps.append((code, s["name"], kind, item.get("period") or item.get("date") or item.get("id"),
                     item.get("pub"), item.get("ex"), reason, amount, item.get("source")))

    for table, identity in (("filings", "period"), ("earnings", "period"), ("financials", "period"),
                            ("shares", "date"), ("dividends", "id")):
        rows = s.get(table, [])
        count[table] = len(rows)
        if len({(r[identity], r["pub"]) for r in rows}) != len(rows):
            raise ValueError(f"{code} {table} 同一披露版本重复")
        count[table + "_extra_versions"] = len(rows) - len({r[identity] for r in rows})
        if table in ("shares", "dividends"):
            continue
        for r in rows:
            if table == "filings" and (code, r["period"], r["pub"]) in official and (
                    official[code, r["period"], r["pub"]] == r):
                count["filings_excerpt"] += 1
                gap(table, r, "与旧版摘录一致，仍需逐项复查公告原文和版本时间")
            elif compare_report(r, table, facts.get((code, r["period"]), {})):
                count[table + "_matched"] += 1
            else:
                count[table + "_unmatched"] += 1
                gap(table, r, "在该版本时点无法复原同值记录")
            if table == "filings":
                count["date_only_filings"] += len(r["pub"]) == 10
                missing = [name for key, name in (("profit", "归母净利润"), ("equity", "普通股权益"))
                           if r.get(key) is None]
                if missing:
                    count["partial_filings"] += 1
                    gap(table, r, "该版本缺" + "和".join(missing))
    for r in s["shares"]:
        key = (r["date"], r["pub"], r["total"], r["a"], r.get("h", 0))
        parts = [r["a"], r.get("h", 0), r.get("other", 0)]
        if (key in capital[code] and r["total"] == sum(parts) and min(parts) >= 0
                and all(type(n) is int for n in parts) and r["total"] > 0):
            count["shares_matched"] += 1
        else:
            count["shares_unmatched"] += 1
            gap("shares", r, "来源或 A、H、其他股类合计不符")
    if not s["dividends"]:
        count["no_payout_rows"] += 1
        gap("dividends", {}, "未取得实施事件，不能证明零分红")
    for r in s["dividends"]:
        matches = [p for p, pub, ex, rate in payouts[code] if pub == r["pub"][:10] and ex == r["ex"]
                   and rate == r["per_ten"] and int(p[:4]) == r["year"]
                   and ("-period-" not in r["id"] or r["id"].endswith(p))]
        if len(matches) == 1:
            count["rates_matched"] += 1
        else:
            count["rates_unmatched"] += 1
            gap("dividends", r, "无法唯一匹配原始实施日期、财年和派息率")
        amount = ""
        if "cash_a" in r:
            amount = Decimal(r["cash_a"]).quantize(Decimal("0.01"))
            if amount <= 0 or amount != r["cash_a"]:
                raise ValueError(f"{code} 派现总额非正或超出分位精度")
            count["cash"] += 1
            count["cash_fen"] += int(amount * 100)
        elif "base_a" in r:
            if type(r["base_a"]) is not int or r["base_a"] <= 0 or r["per_ten"] <= 0:
                raise ValueError(f"{code} 参与股数或税前派息无效")
            amount = (Decimal(r["per_ten"]) * r["base_a"] / 10).quantize(Decimal("0.01"), rounding=ROUND_HALF_UP)
            count["derived"] += 1
            count["derived_fen"] += int(amount * 100)
        else:
            count["rate_only"] += 1
            gap("dividends", r, "缺 A 股派现总额和参与分配股数")
        if amount != "":
            if dict(notices.get(r["id"], {}), id=r["id"], pub=r["pub"]) == r:
                count["amount_excerpt"] += 1
            else:
                count["amount_unmatched"] += 1
            gap("dividends", r, "待查实施原文、登记股数、回购扣减及参与股数", amount)
    return count


def save_csv(path, rows):
    path = path.resolve()
    if (not path.is_relative_to((ROOT / ".var").resolve()) or path.suffix.lower() != ".csv"
            or path.is_relative_to((ROOT / ".var/instance").resolve())):
        raise ValueError("缺口明细只允许导出到 .var 下独立的验收目录")
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8-sig", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["代码", "名称", "类别", "报告期或事件", "披露时间", "除息日", "待核原因", "A股金额元", "来源"])
        for row in rows:
            writer.writerow(["'" + v if isinstance(v, str) and v.lstrip().startswith(("=", "+", "-", "@"))
                             else v for v in row])


def main():
    parser = argparse.ArgumentParser(description="以本地快照复核 V1.3 估值基础数据，离线只读")
    parser.add_argument("--batch", type=Path, default=DEFAULT_BATCH)
    parser.add_argument("--waves", type=Path, default=DEFAULT_WAVES)
    parser.add_argument("--csv", type=Path, help="例如 .var/v13-audit/gaps.csv")
    args = parser.parse_args()
    market = exchange_audit(args.batch)
    manifest = read(args.batch / "manifest.json")
    data = read(args.batch / "batch.json")
    stocks = {s["code"]: s for s in data["securities"]}
    waves = read(args.waves)
    active = {s["code"] for s in stocks.values() if not s.get("delisted")}
    if set(waves) != active or len(waves) != len(active):
        raise ValueError("抽样顺序与在市证券身份不一致")
    retired = sorted(stocks.keys() - active)
    groups = {"first20": waves[:20], "first100": waves[:100], "active": waves,
              "retired": retired, "all": waves + retired}
    notices = read(ROOT / "samples/dividends.json")
    official = {(s["code"], r["period"], r["pub"]): r
                for s in read(ROOT / "samples/real/batch.json")["securities"] for r in s["filings"]}
    raw = evidence(args.batch, manifest)
    gaps = []
    results = {c: audit_stock(stocks[c], raw, notices, official, gaps) for c in groups["all"]}
    unverified = [d for d in data["calendar"]["dates"] if d not in data["rosters"]]
    gaps.extend(("", "", "rosters", d, "", "", "缺逐股名录，不能核定全市场分母", "", "") for d in unverified)
    print("market", json.dumps(market, ensure_ascii=False))
    print("waves_sha256", sha256(args.waves.read_bytes()).hexdigest(), "financial_pages", raw[-1],
          "roster_gaps", len(unverified), "gap_rows", len(gaps))
    for group, codes in groups.items():
        total = Counter()
        for code in codes:
            total.update(results[code])
        print(group, json.dumps(total, sort_keys=True))
    for code in groups["first20"] + retired[:1]:
        row = results[code]
        keys = ("filings", "partial_filings", "shares", "dividends", "cash", "derived", "rate_only",
                "halt_days", "ah", "cash_fen", "derived_fen")
        print("|", code, stocks[code]["name"], "|", " | ".join(str(row[k]) for k in keys), "|")
    if args.csv:
        save_csv(args.csv, gaps)
    # The inherited research tables may have pre-archive rows. Always report these
    # separately. A structural discrepancy in any core valuation input fails the run.
    if any(total[key] for key in ("filings_unmatched", "shares_unmatched",
                                  "rates_unmatched", "amount_unmatched")):
        raise SystemExit("核心估值记录匹配失败，请查阅缺口明细")


if __name__ == "__main__":
    main()
