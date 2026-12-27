"""Process-local public data fixtures for tests/history.mjs. Never use the network."""
import io
import json
import os
from pathlib import Path
import time
import urllib.request

if os.environ.get("CS_TEST_HISTORY") != "1":
    raise RuntimeError("Only for the offline history integration test")


def public_prices(request, **kwargs):
    url = request.full_url
    if "/commonSoaQuery.do?" in url:
        assert "sqlId=GW_PL_JYTS_TFPXX" in url
        assert "startStopDate=20250101" in url and "endStopDate=20251231" in url
        halt = dict(productCode="600003", type="LSTP", controlType="TR", stopTime="WH",
                    startStopDate="20251029", endStopDate="20251029")
        page = dict(pageNo=1, pageCount=1, total=1, data=[halt])
        return io.BytesIO(json.dumps(dict(sqlId="GW_PL_JYTS_TFPXX", pageHelp=page)).encode())
    assert "/dayk/" in url
    code = url.split("/dayk/")[1].split("?")[0]
    if code == "600002":
        # A response with no valid data, without waiting for network retries.
        rows = [[20251024, 12, 100]]
    else:
        rows = [[20251028, 8, 120], [20251029, 9, 100], [20251030, 1, 80], [20251031, 2, 90]]
        if code == "600003":
            rows.pop(1)  # Confirmed exchange halt, unlike the unexplained gap for 600002.
    return io.BytesIO(json.dumps(dict(code=code, total=len(rows), begin=0, end=len(rows), kline=rows)).encode())


urllib.request.urlopen = public_prices
# Keep the application package separate from the two test entry points.
# Importing bulk loads its own __main__, which must not pre-load the shim.
__path__.append(str(Path(__file__).resolve().parents[3]))
from .collector import bulk


def statements(client, key, *args, codes, **kwargs):
    # Hold the first download until the test has published a newer daily batch.
    while (client.folder.parent.parent / "hold").exists() and not (client.folder / "pause").exists():
        time.sleep(.03)
    rows = {}
    for code in codes:
        if code == "600002":
            continue
        base = dict(REPORT_DATE="2024-12-31", CURRENCY="CNY", NOTICE_DATE="2025-04-10")
        if key == bulk.INCOME:
            rows[code] = [dict(base, PARENT_NETPROFIT=100)]
        elif key == bulk.BALANCE:
            rows[code] = [dict(base, TOTAL_PARENT_EQUITY=500)]
        elif key == bulk.CAPITAL:
            rows[code] = [dict(base, END_DATE="2025-04-11", TOTAL_SHARES=1000, TOTAL_A_SHARES=1000,
                               H_FREE_SHARE=0, LIMITED_H_SHARES=0, INFO_CODE=None)]
        elif key == bulk.BONUS:
            rows[code] = [dict(base, ASSIGN_PROGRESS="实施分配", PRETAX_BONUS_RMB=2, EX_DIVIDEND_DATE="2025-06-02")]
    return rows


def refresh(folder, end, previous, **kwargs):
    data = bulk.previous_batch(previous)
    stamp = "2025-10-31"
    for s in data["securities"]:
        s["quotes"].append({"date": stamp, "close": 11})
        s["dps_since"], s["dps_until"] = "2024-01-01", stamp
    data["calendar"]["dates"].append(stamp)
    data["as_of"] = data["roster_date"] = stamp
    data["rosters"][stamp] = data["rosters"]["2025-10-30"]
    folder.mkdir(exist_ok=True)
    bulk.write_json(folder / "batch.json", data)
    checksum = bulk.digest((folder / "batch.json").read_bytes())
    bulk.write_json(folder / "manifest.json", dict(complete=True, codes=[s["code"] for s in data["securities"]],
                                                   files=[dict(path="batch.json", sha256=checksum)]))


bulk.fetch_table = statements
bulk.collect_market = refresh
