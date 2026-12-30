"""Offline checks for CompoundScale file-store references. Never follow a path from a JSON file."""
import json
import ntpath
import re
from pathlib import Path, PureWindowsPath


class BackupError(Exception):
    """Only messages suitable for the local operator, never record contents."""


def require(ok, message):
    if not ok:
        raise BackupError(message)


def parse(path, label):
    try:
        data = json.loads(path.read_bytes())
    except (ValueError, RecursionError):
        raise BackupError(f"{label} 不是有效的 JSON 文件") from None
    require(isinstance(data, dict), f"{label} 结构错误")
    return data


def safe_name(name):
    # Use the same relative names on Windows and POSIX. No drive paths or ADS.
    require(isinstance(name, str) and name and "\\" not in name and ":" not in name
            and all(p not in ("", ".", "..") and p.rstrip(" .") == p
                    and not (ntpath.isreserved(p) if hasattr(ntpath, "isreserved")
                             else PureWindowsPath(p).is_reserved()) for p in name.split("/"))
            and all(ord(c) >= 32 for c in name), "清单含不安全的相对路径")
    return name


def headers(files):
    require("current.json" in files, "实例缺少 current.json，请检查实例路径或存储模式")
    yield "current.json"
    for name in sorted(files):
        if re.fullmatch(r"releases/[0-9a-f]{24}\.json", name):
            yield name


def batch_files(manifest):
    require(manifest.get("complete") is True and isinstance(manifest.get("files"), list),
            "引用批次未完成或缺少文件清单")
    items = {}
    for item in manifest["files"]:
        name = safe_name(item["path"])
        require(name not in items and name != "manifest.json"
                and re.fullmatch("[0-9a-f]{64}", item["sha256"]), "批次文件名或摘要无效")
        items[name] = item["sha256"]
    require("batch.json" in items, "批次清单未包含 batch.json")
    return items


def check_tracking(state, watch, check_release):
    """Validate both live and archived links, including after a rebind or watch deletion."""
    prices = state.get("fiscal_valuations") or []
    quotes = {price["id"]: price for price in prices}
    require(len(quotes) == len(prices), "单财年估值编号重复")
    watched = {item["code"] for item in watch.get("items") or []}
    changes = {}
    tracked = pending = 0
    for code, group in watch.get("tracking", {}).items():
        current, tracks = group["current"], group["tracks"]
        if current:
            require(current in tracks and code in watched, "当前估值绑定缺少跟踪版本或自选证券")
            tracked += 1
        confirmed = {}
        for action in group["actions"]:
            key = action["valuation_id"]
            require(key in tracks, "复核记录缺少对应的跟踪版本")
            if action["action"] == "confirm":
                check_release(action, "估值复核")
                count = action["change_count"]
                require(type(count) is int and confirmed.get(key, 0) < count <= len(tracks[key]["changes"])
                        and action["reason"].strip(), "估值复核缺少变更依据或理由")
                confirmed[key] = count
        for key, track in tracks.items():
            price = quotes.get(key)
            require(price and key == track["valuation_id"] and code == track["code"]
                    and all(track[k] == price[k] for k in ("code", "forecast_id", "release_id", "date",
                                                            "listed", "period", "share_class", "target_year"))
                    and track["target_date"] == price["prices"]["target_date"], "估值跟踪与原版估值不符")
            require(all(track["_basis"][k] == track[k] for k in
                        ("code", "date", "listed", "period", "share_class", "target_year", "target_date")),
                    "估值跟踪依据与绑定版本不符")
            ids = set()
            invalid = needs_review = False
            for index, row in enumerate(track["changes"]):
                check_release(row, "估值变化")
                require(row["id"] not in ids, "估值变化编号重复")
                ids.add(row["id"])
                invalid |= row["invalid"]
                if index >= confirmed.get(key, 0):
                    needs_review |= row["impact"]
            require(track["invalid"] is invalid and track["pending"] is (invalid or needs_review)
                    and (not track["pending"] or not track["active"]), "估值暂停或失效状态不一致")
            pending += int(current == key and track["pending"])
            changes[(code, key)] = ids

    def check_changes(code, source):
        selected = source["change_ids"]
        known = changes.get((code, source["valuation_id"]), set())
        require(isinstance(selected, list) and selected and len(set(selected)) == len(selected)
                and set(selected) <= known, "试算或提醒缺少对应的估值变化")

    for forecast in state.get("fiscal_versions") or []:
        if "tracking" in forecast:
            source = forecast["tracking"]
            check_changes(forecast["code"], source)
            price = quotes[source["valuation_id"]]
            require(source["checked"] is True and forecast["period"] == price["period"]
                    and forecast["listed"] == price["listed"], "试算预测与原估值的依据不符")
    for alert in watch.get("alerts") or []:
        if not alert.get("kind", "").startswith("fiscal_"):
            continue
        check_release(alert, "单财年提醒")
        key = alert["valuation_id"]
        require((alert["code"], key) in changes and quotes[key]["forecast_id"] == alert["forecast_id"],
                "单财年提醒缺少对应的跟踪版本")
        if alert["kind"] == "fiscal_pending":
            check_changes(alert["code"], alert)

    decisions = state.get("decisions", [])
    require(len({row["id"] for row in decisions}) == len(decisions), "决策编号重复")
    for row in decisions:
        check_release(row, "私人决策")
        price = quotes.get(row["valuation_id"])
        snapshot = row["valuation"]
        require(price and row["code"] == price["code"] and row["forecast_id"] == price["forecast_id"]
                and all(snapshot[k] == price[k] for k in ("id", "code", "forecast_id", "listed", "share_class",
                                                            "date", "target_year", "release_id"))
                and snapshot["target_date"] == price["prices"]["target_date"]
                and all(snapshot[k] == price["valuation"][k] for k in ("target_price", "buy_limit")),
                "私人决策与原版估值不符")
        # These are snapshots. A later ledger edit or project deletion is valid.
        if row["transaction_id"]:
            trade = row["transaction"]
            require(trade and trade["id"] == row["transaction_id"] and trade["code"] == row["code"]
                    and trade["kind"] == row["action"], "私人决策与原始流水快照不符")
        if row["run_id"]:
            opinion = row["conclusion"]
            require(opinion and opinion["id"] == row["run_id"] and opinion["revision"] == row["verdict_revision"]
                    and opinion["conclusion"] == row["judgment"], "私人决策与原始研究结论不符")
            check_release(opinion, "私人决策关联结论")
    return {"decisions": len(decisions), "tracked_valuations": tracked, "pending_reviews": pending}


def inspect_instance(root: Path, files, sources):
    """Check existing references against the bytes actually copied, not just a new file inventory."""
    def expect(name, digest=None):
        require(name in files, f"缺少引用文件 {name}")
        if digest is not None:
            require(files[name]["sha256"] == digest, f"引用文件校验失败 {name}")

    def read(name):
        expect(name)
        return parse(root / name, name)

    current = read("current.json")
    version = current["id"]
    require(re.fullmatch("[0-9a-f]{24}", version), "当前发布编号无效")
    expect(f"releases/{version}.json")
    refs = list(headers(files))
    require(set(sources) == set(refs), "发布来源索引与备份不符")
    release_ids = {Path(name).stem for name in refs[1:]}

    def check_release(record, label):
        require(record.get("release_id") in release_ids, f"{label}缺少对应的行情发布版本")

    total_securities = 0
    for name in refs[1:]:
        release = read(name)
        require(isinstance(release["batch"]["securities"], list), f"行情快照异常 {name}")
        if name == f"releases/{version}.json":
            total_securities = len(release["batch"]["securities"])
        if "layout" in release:
            require(release["layout"] == "market-parts-v1", f"未知发布格式 {name}")
            for group in ("records", "quotes", "rosters"):
                if group == "rosters" and group not in release:
                    continue
                for digest in release[group].values():
                    require(re.fullmatch("[0-9a-f]{64}", digest), f"分片编号异常 {name}")
                    expect(f"releases/parts/{digest}.json", digest)

    for rel in set(sources.values()):
        if rel is None:
            continue
        safe_name(rel)
        manifest = read(f"{rel}/manifest.json")
        for name, digest in batch_files(manifest).items():
            expect(f"{rel}/{name}", digest)

    state = read("private/research.json") if "private/research.json" in files else {}
    for doc in state.get("documents") or []:
        name = safe_name(doc["file"])
        key = safe_name(doc["id"])
        require("/" not in name and "/" not in key, "资料索引路径无效")
        require(doc.get("sha256") and doc.get("parts_hash"), "研究资料缺少原件或提取内容摘要")
        expect("private/" + name, doc["sha256"])
        expect(f"private/{key}.parts.json", doc["parts_hash"])

    # A consistent file copy can still contain dangling business references.
    forecasts = state.get("fiscal_versions") or []
    by_id = {entry["id"]: entry for entry in forecasts}
    require(len(by_id) == len(forecasts), "单财年预测编号重复")
    for entry in forecasts:
        check_release(entry, "单财年预测")
    for price in state.get("fiscal_valuations") or []:
        forecast = by_id.get(price["forecast_id"])
        require(forecast is not None, "单财年估值缺少对应的预测")
        require(all(price[key] == forecast[key] for key in
                    ("code", "release_id", "snapshot_id", "review_id", "review_hash")),
                "单财年估值与预测的依据不一致")
    for note in state.get("fiscal_notes") or []:
        require(note["id"] in by_id, "单财年复盘缺少对应的预测")
        check_release(note, "单财年复盘")

    valuation_plans = 0
    for name in files:
        if not re.fullmatch(r"private/valuations/6[0-9]{5}\.json", name):
            continue
        plans = json.loads((root / name).read_bytes())
        require(isinstance(plans, list), f"估值方案格式错误 {name}")
        for plan in plans:
            require(plan["code"] == Path(name).stem, f"估值方案证券代码不一致 {name}")
            check_release(plan, "估值方案")
        valuation_plans += len(plans)

    def portfolio(section):
        name = f"private/portfolio-{section}.json"
        if name not in files:
            return {}
        record = read(name)
        require(isinstance(record["data"], dict) and isinstance(record["revision"], int)
                and record["revision"] >= 0, f"组合记录格式错误 {name}")
        return record["data"]

    watch = portfolio("watch")
    ledger = portfolio("ledger")
    notes = [n for n in files if re.fullmatch(r"private/notes/[^/]+\.json", n)]
    screens = [n for n in files if re.fullmatch(r"private/screens/[^/]+\.jsonl", n)]
    for name in notes:
        require(read(name)["id"] == Path(name).stem, f"笔记编号与文件名不符 {name}")
    for name in screens:
        with (root / name).open("rb") as data:
            header = json.loads(data.readline())
            details = json.loads(data.read())
        require(header["id"] == Path(name).stem and isinstance(details, dict), f"筛选记录错误 {name}")
        check_release(header, "历史选股")
        require(header["count"] == len(details["codes"])
                and details["codes"] == [row["code"] for row in details["rows"]],
                f"历史选股结果与摘要不一致 {name}")
    return {
        **check_tracking(state, watch, check_release),
        "release_id": version, "releases": len(refs) - 1,
        "securities": total_securities,
        "documents": len(state.get("documents") or []),
        "forecasts": len(forecasts),
        "valuations": len(state.get("fiscal_valuations") or []),
        "valuation_plans": valuation_plans,
        "review_notes": len(state.get("fiscal_notes") or []),
        "screens": len(screens), "notes": len(notes),
        "watch": len(watch.get("items") or []),
        "unread": sum(not x.get("read") for x in watch.get("alerts") or []),
        "transactions": len(ledger.get("entries") or []),
    }
