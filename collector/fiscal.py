"""Prepare selected, licensed local disclosures as independently selectable TXT lines."""
import argparse
import json
from pathlib import Path
from urllib.parse import urlsplit

from .source_trial import VERSION_KEYS, convert, _day, _symbol

TABLES = {"filings": "period", "shares": "date", "operations": "period", "dividends": "ex"}


def collect(paths, code, listed, cutoff, tables):
    code, listed, cutoff = _symbol(code), _day(listed), _day(cutoff)
    if not tables or set(tables) - TABLES.keys() or cutoff < listed:
        raise ValueError("请核对上市日、收盘日和资料类别")
    seen = {}
    # Keep distinct business versions (including cancellations) until the
    # complete selected scope has been inspected. Never follow a returned URL.
    latest = {}
    for path in paths:
        data = convert(path, codes=[code])
        stock = data["securities"][0]
        if stock["listed"] != listed:
            raise ValueError("上市身份不符")
        if data["terms"]["export"] is not True:
            raise ValueError("未获准导出供研究使用")
        for group in tables:
            for row in stock[group]:
                pub = row["pub"].replace("T", " ")
                if pub[:10] > cutoff or (pub[:10] == cutoff and (len(pub) == 10 or pub[11:] > "15:00:00")):
                    continue
                period = row[TABLES[group]]
                ref = data["originals"][row["raw_path"]]
                # Corrections often have a different notice URL on the same
                # publisher's site. Preserve independent providers and scopes.
                source = row["source"]
                if source.lower().startswith(("https://", "http://")):
                    source = urlsplit(source).hostname or source
                business = tuple(row[k] for k in VERSION_KEYS[group] if k != "pub")
                key = data["provider"], source, group, business
                values = {k: v for k, v in row.items() if k not in
                          {"raw_path", "raw_sha256", "source", "locator", "pub", "verified"}}
                # Check the extraction before deduplicating even if the file
                # hash and page number agree, regardless of input order.
                if seen.setdefault((key, pub), values) != values:
                    raise ValueError("同口径披露版本冲突，请分别核对原件")
                if key in latest and pub <= latest[key]["pub"]:
                    if pub == latest[key]["pub"] and data["terms"]["cloud"] is not True:
                        latest[key]["cloud"] = False
                    continue
                latest[key] = dict(code=code, listed=listed, group=group, period=period, pub=pub,
                                   captured_at=data["captured_at"], source=row["source"], locator=row["locator"],
                                   sha256=ref, values=values, cloud=data["terms"]["cloud"] is True,
                                   units="人民币元、股，经营数据按所列单位", provider=data["provider"])
    return [r for r in latest.values() if not r["values"].get("cancelled") and r["period"] <= cutoff]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", required=True, action="append", type=Path)
    parser.add_argument("--code", required=True)
    parser.add_argument("--listed", required=True)
    parser.add_argument("--date", required=True)
    parser.add_argument("--table", choices=TABLES, action="append")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        docs = collect(args.input, args.code, args.listed, args.date, args.table or list(TABLES))
        if not docs or args.output.suffix.lower() != ".txt":
            raise ValueError("没有可用原文，或输出文件不是 TXT")
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with args.output.open("x", encoding="utf-8") as output:
            for r in docs:
                output.write("CS-FISCAL " + json.dumps(r, ensure_ascii=False, allow_nan=False) + "\n")
        print(f"已整理 {len(docs)} 条披露，上传前请逐项核对来源、时点和使用授权。")
    except (ValueError, KeyError, TypeError, OSError) as exc:
        parser.error(str(exc) if type(exc) is ValueError else "原件或授权清单无法读取，或输出文件已存在")


if __name__ == "__main__":
    main()
