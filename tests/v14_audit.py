"""Audit the same cohorts from local free releases without re-licensing either as a vendor."""
import argparse
import collections
import json
import os
from pathlib import Path
import subprocess


def report(exe, batch, day, sample):
    proc = subprocess.run([str(exe.resolve()), "--source-trial", str(batch), day, sample],
                          env={k: v for k, v in os.environ.items() if not k.upper().startswith("CS_")},
                          stdout=subprocess.PIPE, check=True)
    data = json.loads(proc.stdout)
    assert data["cutoff_at"] == day + " 15:00:00" and not data["provider"]
    assert data["release_id"] == data["source_index"]["release_id"]
    fields = {}
    for row in data["rows"]:
        key = (row["code"], row["group"], row["field"], row["key"])
        assert key not in fields, key
        fields[key] = row["base"]
        assert row["candidate"] is None and row["status"] in ("gap", "missing")
    identities = {(k[0], v) for k, v in fields.items() if k[2] == "listed"}
    assert len(identities) == data["count"]
    for line in data["metrics"]:
        assert line["base"] == line["candidate"] <= line["total"] <= data["active"] and not line["added"]
        assert line["base"] + line["missing"] + line["na"] == line["total"] and not line["lost"]
    metrics = {r["field"]: [r["base"], r["total"]] for r in data["metrics"]}
    counts = {r["field"]: [r["base"], r["total"]] for r in data["summary"]}
    print(data["release_id"], sample, data["count"], data["active"], metrics, flush=True)
    print("fields", {k: counts[k] for k in ("close", "profit", "equity", "base_a", "cash_a", "buyback_a",
                                            "review", "generation", "aluminum_price") if k in counts}, flush=True)
    if "history" in data:
        print("history", data["history"]["sessions"], data["history"]["base"], flush=True)
    return identities, fields


def distributions(fields):
    # Keep multiplicity: two payouts with the same values must not collapse
    # into a single event. This check never changes or merges business keys.
    payments = collections.defaultdict(dict)
    for (code, group, field, key), value in fields.items():
        if group == "dividends" and field != "review" and value is not None:
            payments[code, key][field] = value
    return collections.Counter((code, tuple(sorted(row.items()))) for (code, _), row in payments.items())


def audit():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("batch", type=Path)
    parser.add_argument("day")
    parser.add_argument("--previous", type=Path, help="second local release for the same day and securities")
    args = parser.parse_args()
    last = set()
    for size in ("20", "100", "all"):
        ids, current = report(args.exe, args.batch, args.day, size)
        assert ids.issuperset(last), "smaller cohort missing from wider audit"
        last = ids
        if args.previous:
            old_ids, old = report(args.exe, args.previous, args.day, size)
            if old_ids != ids:
                raise ValueError("Listing identities differ. Reconcile the rosters before comparing these releases.")
            changes = collections.Counter()
            filings = set()
            for key in current.keys() | old.keys():
                x, y = old.get(key), current.get(key)
                if x != y:
                    state = "added" if x is None else "lost" if y is None else "different"
                    changes[key[2] + "/" + state] += 1
                    if key[1] == "filings":
                        filings.add(key[0])
            print("previous -> current", dict(sorted(changes.items())), flush=True)
            left, right = distributions(old), distributions(current)
            print("dividend content only, unmatched before/after",
                  sum((left - right).values()), sum((right - left).values()))
            print("filings affected", len(filings), sorted(filings)[:10], flush=True)


if __name__ == "__main__":
    audit()
