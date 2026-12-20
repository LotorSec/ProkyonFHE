"""Run the isolated v7 graph diagnostic or verify that its loader selects the correct library."""
import argparse
import csv
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys

STAGES=("slot_to_coeff","scale_lift_trace","coeff_to_slot","split_components",
        "paired_evalmod","recombine","output_copy","graph_span")
TEST="--gtest_filter=Cheddar/Testbed32.ProkyonFHE/bootparam_35_stc_first_json"


def parse_events(text, count, offset):
    rows=[]
    for line in text.splitlines():
        if not line.startswith("PK_STAGE "): continue
        _,idx,kind,*times=line.split()
        values=list(map(float,times))
        if len(values)!=8 or not all(math.isfinite(t) and t>=0 for t in values):
            raise ValueError("Bad event timing")
        if values[-1]<=0 or abs(sum(values[:-1])-values[-1])>max(2.,values[-1]*.001):
            raise ValueError("Events did not cover one contiguous graph span")
        rows.append((int(idx),int(kind),*values))
    expected=[(i,k) for i in range(offset,offset+count) for k in (0,1)]
    if [r[:2] for r in rows]!=expected: raise ValueError("Missing or reordered event rows")
    return rows


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory",type=Path)
    parser.add_argument("--check-only",action="store_true")
    parser.add_argument("--count",type=int,default=16)
    args=parser.parse_args()
    d=args.directory.resolve()
    count=args.count
    if not 1<=count<=256: raise ValueError("Use 1 through 256 inputs per domain")
    offset=51000
    subprocess.run(["sha256sum","-c","profile.sha256"],cwd=d,check=True)
    exe=d/"prokyon_profile"
    env={k:v for k,v in os.environ.items() if not k.startswith(("VR5_","VR6_","VR7_","GTEST_"))
         and k not in ("LD_PRELOAD","INPUT5","TIMING5")}
    env.update({k:str(v) for k,v in json.loads((d/"choices.json").read_text())["v7"]["env"].items()})
    env.update(LD_LIBRARY_PATH=str(d)+":"+env.get("LD_LIBRARY_PATH",""), CHEDDAR_HOST7="1",
               CHEDDAR_THREADS="8",CHEDDAR_DECODE="fast",MODE5="1",WARM5="5",N5=str(count),
               SLOTS5="32768",OFFSET5=str(offset),TIMING5="1")
    linked=subprocess.check_output(["ldd","-r",exe],env=env,text=True,stderr=subprocess.STDOUT)
    m=re.search(r"libcheddar\.so\s+=>\s+(\S+)",linked)
    if not m or Path(m[1]).resolve()!=d/"libcheddar.so" or "undefined symbol" in linked or "not found" in linked:
        raise ValueError("Incorrect diagnostic library selection")
    testlist=subprocess.check_output([exe,"--gtest_list_tests",TEST],env=env,text=True)
    if testlist.count("ProkyonFHE/bootparam_35_stc_first_json")!=1:raise ValueError("Missing fixture")
    print("Isolated profile library and 35_stc_first fixture loaded.")
    if args.check_only:return
    gpu=subprocess.check_output(["nvidia-smi","--query-gpu=name,compute_cap","--format=csv"],text=True)
    if not re.search(r"B300.*10\.3",gpu): raise ValueError("B300 required")
    log=d/"diagnostic.log"
    with log.open("xb") as stream:
        subprocess.run([exe,TEST],cwd=d,env=env,check=True,stdout=stream,stderr=subprocess.STDOUT,timeout=600)
    text=log.read_text()
    sys.path.insert(0,str(d))
    import cheddar_records, audit6
    cfg=dict(preset="35_stc_first",mode=1,input=-1,offset=offset,warm=5,count=count)
    audit6.parse(text,cfg,dict(round=0,record=cheddar_records.parse(text)))
    rows=parse_events(text,count,offset)
    with (d/"stages.csv").open("x",newline="") as stream:
        out=csv.writer(stream)
        out.writerow(["index","domain"]+[s+"_us" for s in STAGES])
        out.writerows((i,audit6.KIND[k],*ts) for i,k,*ts in rows)
    print("Diagnostic medians in microseconds. Instrumented launches only.")
    for k,kind in enumerate(audit6.KIND):
        for j,name in enumerate(STAGES):
            print(kind,name,statistics.median(r[2+j] for r in rows if r[1]==k))


if __name__=="__main__":main()
