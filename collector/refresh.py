"""Daily refresh outcomes consumed by the C++ scheduler. Never expose upstream bodies."""
from datetime import datetime, timezone
from email.utils import parsedate_to_datetime
from http.client import HTTPException
import math
from urllib.error import HTTPError, URLError

ERRORS = (ValueError, KeyError, TypeError, OSError, IndexError, OverflowError, AttributeError, HTTPException)


class StaleClose(ValueError):
    """A valid but older close must not masquerade as today's update."""


class InvalidSource(ValueError):
    """Safe local diagnostic, using only trusted labels and validated codes."""


def _retry_after(headers):
    value = (headers or {}).get("Retry-After", "").strip()
    if value.isascii() and value.isdecimal() and len(value) <= 9:
        return int(value)
    try:
        until = parsedate_to_datetime(value)
        return max(0, math.ceil((until - datetime.now(timezone.utc)).total_seconds()))
    except (ValueError, OverflowError, TypeError):
        return 0


def classify(exc):
    # Return only local diagnostics. URLs, HTTP error messages and provider
    # response bodies may include private query strings or credentials.
    if isinstance(exc, StaleClose):
        return "stale", "来源尚未提供目标交易日的有效收盘行情", 0
    if isinstance(exc, InvalidSource):
        return "invalid", str(exc), 0
    if isinstance(exc, HTTPError):
        if exc.code in (401, 403, 407):
            return "auth", "来源拒绝访问，请检查权限", 0
        if exc.code in (408, 425, 429) or 500 <= exc.code <= 599:
            msg = "来源限频" if exc.code == 429 else "来源暂时不可用"
            return "transient", msg, _retry_after(exc.headers)
        return "invalid", "来源请求被拒，请检查接口", 0
    if isinstance(exc, (URLError, TimeoutError, ConnectionError, HTTPException)):
        return "transient", "网络中断或来源响应超时", 0
    if isinstance(exc, OSError):
        return "invalid", "本地读写失败，请检查目录权限和可用空间", 0
    return "invalid", "数据结构、记录完整性或原件校验异常，请核对来源", 0


class Refresh:
    def __init__(self, phase, target_day):
        self.phase = phase
        self.target_day = target_day
        self.actual_date = ""
        self.sources = {}
        self.counts = {}
        self.changes = {}

    def source(self, name, status="running", count=None, message=""):
        item = {"name": name, "status": status}
        if count is not None:
            item["count"] = count
        if message:
            item["message"] = message
        self.sources[name] = item

    def check_date(self, actual):
        self.actual_date = actual
        if self.target_day:
            if actual < self.target_day:
                raise StaleClose()
            if actual > self.target_day:
                raise ValueError("快照日期晚于任务目标日")

    def report(self, exc=None):
        if exc is None:
            kind, message, seconds = "success", "原始数据已采集，等待发布校验", 0
        else:
            kind, message, seconds = classify(exc)
            for item in self.sources.values():
                if item["status"] == "running":
                    item.update(status="failed", message=message)
        result = dict(kind=kind, actual_date=self.actual_date, message=message,
                      sources=list(self.sources.values()), phase=self.phase, target_day=self.target_day)
        if seconds:
            result["retry_after_seconds"] = seconds
        if self.counts:
            result["counts"] = self.counts
        if self.changes:
            result["changes"] = self.changes
        return result


def changes(previous, current):
    """Compare immutable versions, counting each business event once per feed."""
    result = dict(added=0, updated=0, cancelled=0, affected=0)
    prior = {s["code"]: s for s in previous.get("securities", [])}
    affected = []
    for stock in current:
        code = stock["code"]
        old = prior.get(code, {})
        touched = False
        for table, key in (("filings", "period"), ("shares", "date"), ("dividends", "id"),
                           ("financials", "period"), ("earnings", "period")):
            if stock.get(table) == old.get(table):
                continue
            known = {(r[key], r["pub"]) for r in old.get(table, [])}
            existed = {k for k, _ in known}
            for row in stock.get(table, []):
                if (row[key], row["pub"]) in known:
                    continue
                kind = "cancelled" if row.get("cancelled") else "updated" if row[key] in existed else "added"
                result[kind] += 1
                touched = True
                existed.add(row[key])
        if touched:
            affected.append(code)
    result["affected"] = len(affected)
    return result, affected
