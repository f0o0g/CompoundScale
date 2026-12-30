"""Offline V1.4 source adapters. Never opens credentials or publishes a batch.

python -m collector.source_trial --input samples/source-trial/example.json --output .var/trial.json
python -m collector.source_trial --batch samples/real --terms samples/source-trial/archive-terms.json --captured-at "2025-11-01 12:00:00" --output .var/archive.json

Original paths are relative to the input directory. Retain it alongside the
trial output. Comparison, as-of visibility and all calculations stay in C++.
"""
import argparse
from decimal import Decimal, InvalidOperation
import json
import math
from pathlib import Path
import re
import sys

from .__main__ import digest
from .evidence import _distinct
from .provenance import publication

UNITS = dict(amount="CNY", shares="shares", price="CNY/share", h_price="HKD/share", fx="CNY/HKD")
RIGHTS = ("personal", "cloud", "retention", "export", "multi_user")
COSTS = ("annual_cny", "delay_minutes", "requests_per_minute", "saved_minutes")
VALUE_KEYS = {
    "quotes": "date close status h_price h_time fx fx_time h_session_closed",
    "roster": "date member",
    "filings": "period profit equity",
    "shares": "date total a h other",
    "dividends": "id year ex paid record record_a buyback_a base_a per_ten dps_a cash_a cash_h_cny",
    "dividend_reviews": "since until ids zero",
    "operations": "period field value unit scope",
}
OPERATIONS = {"volume", "price", "cost", "inflow", "generation", "aluminum_price",
              "energy_price", "dividend_policy", "weighted_shares"}
AMOUNT = {"profit", "equity", "cash_a", "cash_h_cny"}
SHARES = {"total", "a", "h", "other", "record_a", "buyback_a", "base_a"}
META = {"source", "raw_path", "raw_sha256", "locator", "pub", "verified", "cancelled", "currency", "adjusted"}
VERSION_KEYS = {
    "quotes": ("date",), "roster": ("date",), "filings": ("period", "pub"),
    "shares": ("date", "pub"), "dividends": ("id", "pub"),
    "dividend_reviews": ("since", "until", "pub"), "operations": ("period", "field", "scope", "pub"),
}


def _array(value):
    if not isinstance(value, list):
        raise ValueError("证券、响应、明细和事件列表须为 JSON 数组")
    return value


def _read(raw, *, archive=False):
    def invalid(_):
        raise ValueError("JSON 含非有限数值")

    def precise(value):
        # Do not round a fractional share into a whole share before unit conversion.
        number = float(value)
        if not math.isfinite(number) or Decimal(str(number)) != Decimal(value):
            raise ValueError("候选数字无法无损转换，请核对精度和单位")
        return number

    try:
        return json.loads(raw, object_pairs_hook=_distinct, parse_constant=invalid,
                          parse_float=float if archive else precise)
    except InvalidOperation as exc:
        raise ValueError("候选数字超出有效范围") from exc


def _day(value):
    if isinstance(value, str) and re.fullmatch(r"[0-9]{8}", value):
        value = f"{value[:4]}-{value[4:6]}-{value[6:]}"
    if not isinstance(value, str) or len(value) != 10:
        raise ValueError("日期须为 YYYY-MM-DD 或 YYYYMMDD")
    return publication(value)


def _stamp(value):
    return _day(value) if isinstance(value, str) and len(value) <= 10 else publication(value)


def _symbol(value):
    if not isinstance(value, str) or not re.fullmatch(r"(?:600|601|603|605|688)[0-9]{3}(?:\.SH)?", value):
        raise ValueError("请提供沪市六位 A 股代码或对应 .SH 代码")
    return value[:6]


def _text(value, limit=512):
    if (not isinstance(value, str) or not value.strip() or len(value.encode("utf-8")) > limit
            or any(ord(c) < 32 for c in value)):
        raise ValueError("数据源名称、使用依据、原件位置或经营口径缺失或过长")
    if re.search(r"(?i)(?:api[_-]?key|token|password|secret|authorization)\s*[:=]|bearer\s+\S+|://[^/\s]+@", value):
        raise ValueError("请移除来源或定位中的凭据")
    return value.strip()


def _number(value):
    if type(value) not in (int, float) or abs(value) > 10**16 or not math.isfinite(value):
        raise ValueError("原始数值无效")
    return value


def _terms(raw):
    if not isinstance(raw, dict) or set(raw) - {*RIGHTS, *COSTS, "reference"}:
        raise ValueError("未知试用条款字段")
    if raw.get("personal") is not True or raw.get("retention") is not True:
        raise ValueError("请先核实个人使用和本地留存授权")
    terms = dict(reference=_text(raw["reference"]))
    for key in RIGHTS:
        if raw.get(key) is not None and type(raw[key]) is not bool:
            raise ValueError("授权项只能填 true、false 或 null")
        terms[key] = raw.get(key)
    for key in COSTS:
        if raw.get(key) is not None and _number(raw[key]) < 0:
            raise ValueError("费用、延迟、频次和节约时间不能为负数")
        terms[key] = raw.get(key)
    return terms


def _scales(units):
    amount = {"CNY": 1, "万元": 10000, "亿元": 10**8}.get(units.get("amount"))
    shares = {"shares": 1, "万股": 10000, "亿股": 10**8}.get(units.get("shares"))
    if not amount or not shares or dict(units, amount="CNY", shares="shares") != UNITS:
        raise ValueError("缺少单位、币种不符或不支持的金额、股数单位")
    return amount, shares


def _scale(value, factor, quantity):
    scaled = Decimal(str(_number(value))) * factor
    if abs(scaled) > 10**16 or quantity and (not 0 <= scaled <= 10**15 or scaled != int(scaled)):
        raise ValueError("数值越界或未能还原为非负整数股")
    return int(scaled) if scaled == int(scaled) else float(scaled)


def _path(name):
    if (_text(name) != name or ".." in name or ":" in name or "\\" in name
            or any(part in ("", ".") for part in name.split("/"))):
        raise ValueError("相对原件路径无效")
    return name


def _attachment(root, originals, name, expected):
    _path(name)
    path = (root / name).resolve()
    if not path.is_relative_to(root) or not path.is_file() or not path.stat().st_size:
        raise ValueError("原件必须位于输入目录内且不能为空")
    if name not in originals:
        originals[name] = digest(path.read_bytes())
    if expected != originals[name]:
        raise ValueError("原件哈希校验失败")
    return name


def _basis(raw):
    if (raw.get("adjusted", False) is not False or raw.get("adj") or raw.get("qfq") or raw.get("hfq")
            or raw.get("currency", "CNY") != "CNY"):
        raise ValueError("只能对照不复权行情和人民币报表，H 股与汇率须单列")


def _row(table, raw, locator, source, root, originals, filename, scales, archive):
    _basis(raw)
    keys = VALUE_KEYS[table].split()
    if not archive and set(raw) - {*keys, *META}:
        raise ValueError("含非原始字段或不支持的列")
    row = {k: raw[k] for k in keys if k in raw}
    for key in row.keys() & {"date", "period", "since", "until", "record", "ex", "paid"}:
        row[key] = _day(row[key])
    for key in row.keys() & {"h_time", "fx_time"}:
        if row[key] is not None:
            row[key] = _stamp(row[key])
    if table not in ("quotes", "roster"):
        row["pub"] = _stamp(raw["pub"])
    elif "pub" in raw or raw.get("cancelled"):
        raise ValueError("行情和名录须按交易日提供，不接受披露版本或撤销")
    for key in ("verified", "cancelled"):
        if key in raw:
            if type(raw[key]) is not bool:
                raise ValueError("核验和撤销标记须为布尔值")
            row[key] = raw[key]
    if table == "quotes":
        if "h_session_closed" in row and type(row["h_session_closed"]) is not bool:
            raise ValueError("H 股休市标记须为布尔值")
        priced = row["close"] is not None
        status = row.setdefault("status", "priced" if priced else "missing")
        if status not in (("priced", "traded", "normal") if priced else ("suspended", "untraded", "missing")):
            raise ValueError("交易状态和收盘价不符")
    if table == "operations":
        field = row["field"]
        if field not in OPERATIONS:
            raise ValueError("未知经营指标")
        for key in ("unit", "scope"):
            row[key] = _text(row[key], 100)
        if row.get("cancelled"):
            if row.get("value") is not None:
                raise ValueError("撤销的经营记录请勿另附数值")
        elif field == "weighted_shares":
            factor = {"shares": 1, "股": 1, "万股": 10000, "亿股": 10**8}.get(row["unit"])
            if not factor:
                raise ValueError("加权股数须附股数单位")
            row.update(value=_scale(row["value"], factor, True), unit="shares")
            if row["value"] == 0:
                raise ValueError("加权股数须为正数")
        elif field == "dividend_policy":
            row["value"] = _text(row["value"])
        else:
            _number(row["value"])
    for key in row.keys() & (AMOUNT | SHARES):
        if row[key] is not None:
            row[key] = _scale(row[key], scales[int(key in SHARES)], key in SHARES)
    for key in row.keys() & {"close", "h_price", "fx", "per_ten", "dps_a"}:
        if row[key] is not None and _number(row[key]) <= 0:
            raise ValueError("价格、汇率及每十股派息须为正数")
    if "raw_path" in raw:
        filename = _attachment(root, originals, raw["raw_path"], raw["raw_sha256"])
        row["raw_sha256"] = originals[filename]
        locator = raw["locator"]
    elif row.get("verified") or table == "dividend_reviews" or "raw_sha256" in raw:
        raise ValueError("人工核验记录须另附原件、哈希和定位")
    row.update(source=_text(raw.get("source") or source), raw_path=filename,
               locator=_text(raw.get("locator", locator)))
    return row


def _tushare(stock, raw, filename, captured, index):
    """Read exported response tables without sending a request or reading a token."""
    for page, response in enumerate(_array(raw["responses"])):
        api = response["api_name"]
        if (api not in ("daily", "income") or type(response["code"]) is not int or response["code"] != 0 or
                set(response) - {"api_name", "code", "data", "msg", "request_id"}):
            raise ValueError("仅接受成功的 Tushare daily 和 income 原始响应，不能含 Token")
        data = response["data"]
        fields = _array(data["fields"])
        # V1.1 queries these projections. Do not accept arbitrary payloads,
        # pre-calculated ratios, credentials or a partial page as complete.
        if set(data) - {"fields", "items", "has_more"} or data.get("has_more", False) is not False:
            raise ValueError("响应数据含未知字段或分页不完整")
        if api == "daily":
            required = {"ts_code", "trade_date", "close"}
            optional = {"open", "high", "low", "pre_close", "change", "pct_chg", "vol", "amount"}
        else:
            required = {"ts_code", "end_date", "report_type", "n_income_attr_p"}
            optional = {"ann_date", "f_ann_date", "revenue", "n_income", "update_flag", "comp_type", "end_type"}
        if len(set(fields)) != len(fields) or required - set(fields) or set(fields) - required - optional:
            raise ValueError("响应列缺失、重复或超出支持范围")
        for idx, values in enumerate(_array(data["items"])):
            if not isinstance(values, list) or len(values) != len(fields):
                raise ValueError("响应列数不一致")
            item = dict(zip(fields, values))
            _basis(item)
            if item["ts_code"] != stock["code"] + ".SH":
                raise ValueError("导出记录与证券代码不符")
            ref = dict(source="Tushare Pro / " + api, raw_path=filename,
                       locator=f"/securities/{index}/responses/{page}/data/items/{idx}")
            if api == "daily":
                if _number(item["close"]) <= 0:
                    raise ValueError("不复权收盘价必须为正")
                stock["quotes"].append(dict(ref, date=_day(item["trade_date"]), close=item["close"], status="priced"))
            else:
                if str(item["report_type"]) != "1":
                    raise ValueError("利润表须为标准合并报表")
                period = _day(item["end_date"])
                notices = [_day(item[k]) for k in ("ann_date", "f_ann_date") if item.get(k) not in (None, "")]
                if not notices or min(notices) < period or max(notices) > captured[:10]:
                    raise ValueError("报告期、公告和导出时间顺序错误")
                announced = max(notices)
                # Current-only snapshots cannot establish an original filing.
                # Keep the vendor date as evidence, never backdate a revision.
                ref["locator"] += f" · n_income_attr_p · 公告日 {announced}"
                available = announced if announced == captured[:10] else captured
                stock["filings"].append(dict(ref, period=period, pub=available,
                                             profit=_number(item["n_income_attr_p"]), equity=None))


def _check_stock(stock, captured):
    """Enforce chronology and identity before emitting any comparison input."""
    if "delisted" in stock and stock["delisted"] <= stock["listed"]:
        raise ValueError("退市日须晚于上市日")
    for table, fields in VERSION_KEYS.items():
        seen = set()
        for row in stock[table]:
            key = tuple(row[k] for k in fields)
            if key in seen:
                raise ValueError("同一业务日期或披露版本重复，无法确定取值")
            seen.add(key)
            if any((row.get(k) or "") > captured for k in ("pub", "h_time", "fx_time")):
                raise ValueError("披露、H 股报价或汇率时刻晚于采集时间")
            if table == "quotes":
                if row["date"] + " 15:00:00" > captured:
                    raise ValueError("采集时尚未到达该日收盘时点")
            elif table == "roster":
                if type(row["member"]) is not bool or row["date"] > captured[:10]:
                    raise ValueError("名录日期或在市标记无效")
            elif table in ("filings", "operations"):
                if row["period"] > row["pub"][:10] or table == "filings" and not row["period"].endswith(
                        ("-03-31", "-06-30", "-09-30", "-12-31")):
                    raise ValueError("报告期或经营期间无效，期间不得晚于披露日")
            elif table == "shares":
                if row.get("total") is not None:
                    parts = [row[k] for k in ("a", "h", "other") if row.get(k) is not None]
                    if not row["total"] or sum(parts) > row["total"] or len(parts) == 3 and sum(parts) != row["total"]:
                        raise ValueError("股本分项与总数不符")
            elif table == "dividends":
                if (_text(row["id"], 160) != row["id"] or type(row["year"]) is not int
                        or not 1900 <= row["year"] <= 9999 or row.get("paid", row["ex"]) < row["ex"]
                        or row.get("record", row["ex"]) > row["ex"]
                        or any((row.get(k) or 0) < 0 for k in ("cash_a", "cash_h_cny"))
                        or any(row.get(k) == 0 for k in ("record_a", "base_a"))):
                    raise ValueError("派息编号、财年、支付日期、股数或金额无效")
                if row.get("record_a") is not None:
                    parts = [row[k] for k in ("buyback_a", "base_a") if row.get(k) is not None]
                    if sum(parts) > row["record_a"] or len(parts) == 2 and sum(parts) != row["record_a"]:
                        raise ValueError("参与分配股数与登记和回购股数不符")
                if not row.get("cancelled"):
                    per, ten = row.get("dps_a"), row.get("per_ten")
                    if ten is not None:
                        if per is not None and abs(ten / 10 - per) >= 1e-9:
                            raise ValueError("每股与每十股派息金额不符")
                        per = ten / 10
                    base, cash = row.get("base_a"), row.get("cash_a")
                    if per is not None and base is not None and cash is not None:
                        # Match the comparison service's rounding to the nearest fen.
                        if math.floor(per * base * 100 + 0.5) != math.floor(cash * 100 + 0.5):
                            raise ValueError("派现总额与分配股数复算不符")
            elif table == "dividend_reviews":
                ids = _array(row["ids"])
                if (row["since"] > row["until"] or row["until"] > captured[:10]
                        or type(row["zero"]) is not bool or row["zero"] != (not ids)
                        or not ids and row["pub"][:10] < row["until"]
                        or any(_text(k, 160) != k for k in ids) or len(set(ids)) != len(ids)):
                    raise ValueError("分红核验区间、编号或零分红标记无效")


def _archive_index(root, originals, doc, dates):
    """Bind each V1.3 attachment to the same manifest as the batch."""
    name = "manifest.json"
    raw = (root / name).read_bytes()
    manifest = _read(raw)
    originals[name] = digest(raw)
    files = _array(manifest["files"])
    hashes = {f["path"]: f["sha256"] for f in files}
    if (doc["complete"] is not True or manifest["complete"] is not True
            or len(hashes) != len(files) or hashes.get("batch.json") != originals["batch.json"]):
        raise ValueError("归档批次或校验清单无效")
    units = manifest["units"]
    if any(units.get(k) != UNITS[k] for k in ("amount", "shares", "price")) or any(
            units.get(k, UNITS[k]) != UNITS[k] for k in ("fx", "h_price")):
        raise ValueError("归档单位不符")
    evidence = doc.get("evidence_files", {})
    for attachment, checksum in evidence.items():
        if (not re.fullmatch(r"evidence-[a-f0-9]{64}\.bin", attachment)
                or attachment != f"evidence-{checksum}.bin" or hashes.get(attachment) != checksum):
            raise ValueError("归档原件与校验清单不符")
    for day in dates & doc.get("rosters", {}).keys():
        roster = doc["rosters"][day]
        members = roster["members"]
        if not isinstance(members, dict) or not members:
            raise ValueError("归档当日名录数量不符")
        count = doc.get("roster_history", {}).get(day, len(members))
        if type(count) is not int or len(members) != count:
            raise ValueError("归档当日名录数量不符")
        for code, listed in members.items():
            if _symbol(code) != code or _day(listed) > day:
                raise ValueError("归档当日名录证券身份不符")
        for path in roster.get("raw_sources", {}).values():
            _attachment(root, originals, path, evidence[path])
    return evidence


def convert(path, *, archive=False, captured_at=None, terms_path=None, codes=(), dates=()):
    root = (path if archive else path.parent).resolve()
    filename = "batch.json" if archive else _path(path.name)
    if archive:
        if not terms_path or not captured_at:
            raise ValueError("归档须提供明确授权和取得时间")
        terms = _terms(_read(terms_path.read_bytes()))
        if any((root / k).resolve().parent != root for k in ("manifest.json", filename)):
            raise ValueError("批次及校验清单须位于归档目录内")
    elif terms_path or captured_at or dates:
        raise ValueError("通用输入须使用原文件中的条款、日期和取得时间")
    payload = (root / filename).read_bytes()
    originals = {filename: digest(payload)}
    doc = _read(payload, archive=archive)
    _basis(doc)
    if archive:
        fmt, provider, units = "records", "本地免费源归档", UNITS
        dates = {_day(d) for d in dates or [doc["as_of"]]}
        evidence = _archive_index(root, originals, doc, dates)
        if max(dates) > _day(doc["as_of"]) or _day(doc["as_of"]) + " 15:00:00" > publication(captured_at):
            raise ValueError("对照日、归档日或采集时间冲突")
    else:
        if set(doc) - {"provider", "format", "terms", "units", "captured_at", "securities"}:
            raise ValueError("导出文件含未知字段，请移除密钥和无关内容")
        fmt, provider, captured_at = doc["format"], doc["provider"], doc["captured_at"]
        terms = _terms(doc["terms"])
        if fmt not in ("records", "tushare"):
            raise ValueError("格式须为 records 或 tushare")
        units = doc["units"]
        if fmt == "tushare" and units != UNITS:
            raise ValueError("Tushare 原始值仅接受人民币元、股口径")
    captured = publication(captured_at)
    if len(captured_at) != 19:
        raise ValueError("请提供精确到时刻的北京时间")
    scales = _scales(units)
    output = dict(schema=1, provider=_text(provider, 100), captured_at=captured, terms=terms,
                  units=UNITS, originals=originals, securities=[])
    wanted, seen = {_symbol(code) for code in codes}, set()
    for index, item in enumerate(_array(doc["securities"])):
        code = _symbol(item["code"])
        if wanted and code not in wanted:
            continue
        _basis(item)
        tables = VALUE_KEYS if fmt == "records" else ("responses",)
        if code in seen or not archive and set(item) - {"code", "listed", "delisted", *tables}:
            raise ValueError("证券代码重复或含未知字段")
        seen.add(code)
        stock = dict(code=code, listed=_day(item["listed"]), **{key: [] for key in VALUE_KEYS})
        if item.get("delisted") is not None:
            stock["delisted"] = _day(item["delisted"])
        if fmt == "tushare":
            _tushare(stock, item, filename, captured, index)
        else:
            for table in VALUE_KEYS:
                for pos, raw in enumerate(_array(item.get(table, []))):
                    if archive and table == "quotes" and raw["date"] not in dates:
                        continue
                    if archive and "raw_path" in raw and evidence.get(raw["raw_path"]) != raw["raw_sha256"]:
                        raise ValueError("归档记录指向未登记的原件")
                    ref = f"/securities/{index}/{table}/{pos}"
                    source = (item.get("quote_source") if table == "quotes" else None) or doc.get("source", provider)
                    stock[table].append(_row(table, raw, ref, source, root, originals, filename, scales, archive))
        if archive:
            for day in sorted(dates & doc.get("rosters", {}).keys()):
                roster = doc["rosters"][day]
                listed = roster["members"].get(code)
                if code in roster["members"] and listed != stock["listed"]:
                    raise ValueError("归档名录与上市身份不符")
                location = f"/rosters/{day}/members" + (f"/{code}" if listed else "")
                stock["roster"].append(dict(date=day, member=listed is not None, source=_text(roster["source"]),
                                            raw_path=filename, locator=location))
        _check_stock(stock, captured)
        output["securities"].append(stock)
    if not seen or wanted - seen:
        raise ValueError("证券清单为空或指定证券未找到")
    return output


def main():
    parser = argparse.ArgumentParser(description="在本地将已授权的导出文件或免费源归档转换为独立试用 JSON")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--input", type=Path, help="records 或 tushare 格式的离线 JSON")
    group.add_argument("--batch", type=Path, help="已有免费源批次目录")
    parser.add_argument("--terms", type=Path, help="使用 --batch 时声明本人已核实的授权和费用条款 JSON")
    parser.add_argument("--captured-at", help="使用 --batch 时填归档取得时间（北京时间，精确到秒）")
    parser.add_argument("--date", action="append", default=[], help="归档报价及名录日期，可重复，默认批次末日")
    parser.add_argument("--codes", help="只归一指定证券，以英文逗号分隔")
    parser.add_argument("--output", type=Path, required=True, help="新建独立试用 JSON，不覆盖已有文件")
    args = parser.parse_args()
    if args.batch and not (args.captured_at and args.terms):
        parser.error("--batch 必须提供 --captured-at 和 --terms")
    if args.input and (args.captured_at or args.date or args.terms):
        parser.error("--input 不接受 --captured-at、--date 或 --terms")
    try:
        if args.batch and args.output.resolve().is_relative_to(args.batch.resolve()):
            raise ValueError("请将试用文件放在归档批次目录之外")
        doc = convert(args.batch or args.input, archive=bool(args.batch), captured_at=args.captured_at,
                      terms_path=args.terms, codes=args.codes.split(",") if args.codes else (), dates=args.date)
        result = json.dumps(doc, ensure_ascii=False, separators=(",", ":"), allow_nan=False)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with args.output.open("x", encoding="utf-8") as target:
            target.write(result)
    except (ValueError, OSError, TypeError, KeyError, AttributeError, OverflowError, RecursionError) as exc:
        print("离线试用转换失败", str(exc) if type(exc) is ValueError else type(exc).__name__, file=sys.stderr)
        return 1
    print(json.dumps(dict(securities=len(doc["securities"]), originals=len(doc["originals"]))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
