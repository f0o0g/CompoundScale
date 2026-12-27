"""SSE delisting identities and full-session suspension evidence for history imports."""
from bisect import bisect_left, bisect_right
from collections import defaultdict
import re
from urllib.parse import urlencode

from .universe import BOARD, EVENT_API, LIST_API, _day

DELIST_QUERY = "COMMON_SSE_CP_GPJCTPZ_GPLB_GP_L"
SUSPENSION_QUERY = "GW_PL_JYTS_TFPXX"
DELIST_URL = LIST_API + urlencode(dict(
    sqlId=DELIST_QUERY, COMPANY_STATUS="3", type="inParams", isPagination="true",
    **{"pageHelp.pageSize": 1000, "pageHelp.pageNo": 1, "pageHelp.beginPage": 1,
       "pageHelp.endPage": 1, "pageHelp.cacheSize": 1}))


def suspension_url(year):
    return EVENT_API + urlencode(dict(
        sqlId=SUSPENSION_QUERY, startStopDate=f"{year}0101", endStopDate=f"{year}1231",
        isPagination="true", **{"pageHelp.pageSize": 2000, "pageHelp.pageNo": 1}))


def _rows(doc, query):
    # A truncated exchange page cannot prove absence of a trading event.
    page = doc["pageHelp"]
    if (doc.get("sqlId") != query or doc.get("actionErrors") or doc.get("fieldErrors")
            or page["pageNo"] != 1 or page["pageCount"] != 1 or not page["data"]
            or len(page["data"]) != page["total"]):
        raise ValueError("上交所历史变动原件无效或分页不完整")
    return page["data"]


def delistings(doc, start, asof):
    """Return observed A-share removals, never a purported complete historic roster."""
    result = {}
    for row in _rows(doc, DELIST_QUERY):
        code = row["A_STOCK_CODE"]
        # An A+B issuer can also appear in a separate B-share removal row.
        if row["STOCK_TYPE"] == "2":
            continue
        if not re.fullmatch(BOARD.get(row["STOCK_TYPE"], ""), code) or row["STATE_CODE"] != "3":
            raise ValueError("终止上市证券的板块或状态异常")
        end = _day(row["DELIST_DATE"]).isoformat()
        if not start < end <= asof:
            continue
        listed = _day(row["LIST_DATE"]).isoformat()
        if code in result or listed >= end or not row["COMPANY_ABBR"]:
            raise ValueError(f"{code} 终止上市证券身份冲突")
        result[code] = dict(code=code, name=row["COMPANY_ABBR"], listed=listed,
                            industry=row.get("CSRC_CODE_DESC") or "", delisted=end,
                            delisting_source=DELIST_URL, quotes=[], shares=[], filings=[],
                            dividends=[], index_days={})
    return result


def suspensions(doc, year, sessions):
    """Only mark exchange-confirmed, whole trading days. Both end dates are inclusive."""
    result = defaultdict(set)
    for row in _rows(doc, SUSPENSION_QUERY):
        code = row["productCode"]
        if row["controlType"] != "TR" or not any(re.fullmatch(p, code) for p in BOARD.values()):
            continue
        if (row["type"], row["stopTime"]) not in (("LXTP", ""), ("LSTP", "WH")):
            continue
        start = _day(row["startStopDate"]).isoformat()
        stop = _day(row["endStopDate"]).isoformat() if row["endStopDate"] else None
        if start > f"{year}-12-31" or (stop and (start > stop or stop < f"{year}-01-01")):
            raise ValueError(f"{code} 停牌起止日期错误")
        if row["type"] == "LSTP" and start != stop:
            raise ValueError(f"{code} 临时停牌不是单日记录")
        # An open-ended notice only supports dates in the observed calendar.
        left = bisect_left(sessions, max(start, f"{year}-01-01"))
        right = bisect_right(sessions, min(stop or "9999-12-31", f"{year}-12-31"))
        if right > left:
            result[code].update(sessions[left:right])
    return result


def apply_suspensions(quotes, events, start, end):
    """Do not synthesize a close or silently discard conflicting positive trades."""
    for day, source in events.items():
        if start <= day <= end:
            old = quotes.get(day)
            if old and old["close"] is not None:
                raise ValueError(f"{day} 全天停牌与成交行情冲突")
            if not old or old.get("status") != "suspended":
                quotes[day] = dict(date=day, close=None, status="suspended", source=source)
