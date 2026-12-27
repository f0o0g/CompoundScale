"""Isolated daily API fixtures. No network, credentials or real batches."""
from pathlib import Path
from argparse import ArgumentParser
import hashlib
import json
import os
import time

parser=ArgumentParser()
parser.add_argument("--previous",type=Path,required=True)
parser.add_argument("--output",type=Path,required=True)
parser.add_argument("--target-day",required=True)
parser.add_argument("--phase",required=True)
parser.add_argument("--universe",required=True)
args=parser.parse_args()
out=args.output
home=Path(os.environ["CS_HOME"])
assert (home/"test-clock.txt").is_file()
mode=(home/"mode").read_text()
def write(name,value):
    (out/name).write_text(json.dumps(value))
write("status.json",{"progress":"offline","sources":[{"name":"fixture","status":"running"}]})
for i in range(200):
    if not (home/"hold").exists(): break
    time.sleep(.05)
data=json.loads((args.previous/"batch.json").read_bytes())
day=args.target_day
prev=data["as_of"]
if mode in ("stale","transient","auth","rate"):
    write("refresh-result.json",dict(kind="transient" if mode=="rate" else mode,
          actual_date=prev,message="fixture",retry_after_seconds=600 if mode=="rate" else 0))
    raise SystemExit(1)
if mode=="old": day=prev
if day!=prev:
    data["as_of"]=data["roster_date"]=day
    data["rosters"][day]=data["rosters"][prev]
    if (out/"schedule.json").exists():
        data["calendar"]["dates"].extend(json.loads((out/"schedule.json").read_text())["gaps"])
    data["calendar"]["dates"].append(day)
    for s in data["securities"]:
        s["quotes"].append({"date":day,"close":11,"open":10,"low":9,"high":12,"volume":200,"amount":2150})
if mode=="corrupt":
    data["securities"][0]["quotes"][0]["close"]=99
if mode=="badPrice":
    data["securities"][0]["quotes"][-1]["high"]=1
if mode=="late":
    data["securities"][0]["filings"]=[{"period":"2025-09-30","pub":"2025-10-31 20:00:00","profit":120,"equity":500}]
write("batch.json",data)
digest=hashlib.sha256((out/"batch.json").read_bytes()).hexdigest()
write("manifest.json",{"complete":True,"codes":[s["code"] for s in data["securities"]],
                      "files":[{"path":"batch.json","sha256":digest}]})
write("refresh-result.json",{"kind":"success","actual_date":day,"sources":[{"name":"fixture","status":"success"}],
                             "changes":{"added":int(mode=="late"),"updated":0,"cancelled":0,"affected":int(mode=="late")}})
