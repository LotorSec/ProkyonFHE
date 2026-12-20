#!/usr/bin/env python3
"""Audit ProkyonFHE 6 graph-mode trial files using Python 3.9+ and the standard library.

python3 -B audit6.py results --csv tables > audit6.json

Input directory has scoreB.py tag.json files and tag_NN_arm.log files.
Unrelated files are ignored. An explicit --tag can restrict the audit.
Exit 0 means complete, internally consistent groups. Exit 1 means an
invalid group. Exit 2 means at least one failed/unfinished arm was excluded.
No key material, raw decoded arrays or private data are required.
"""
import argparse
from collections import defaultdict
import csv
import hashlib
import json
import math
from pathlib import Path
import re
import statistics as st
import sys

COMMIT = 'ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a'
LEVELS = {'30':(0,19), '35':(0,16), '40':(0,13), '35_stc_first':(3,19)}
SLOTS = 32768
TOL = .001
SHA = re.compile('[a-f0-9]{64}')
NAME = re.compile('[a-zA-Z0-9_-]+')
KIND = ['computed_box', 'direct_unit_circle']
FIELDS = ('refresh_us', 'prepare_us', 'squares_us', 'final_us', 'all3_us',
          'decrypt3_us', 'decode3_us', 'check3_us')
TOKENS = {'C5','DOMAIN5','PROFILE6','P6','W5','D5','R5','G6','END5'}

def check(good, msg):
    if not good:
        raise ValueError(msg)

def digest(raw):
    return hashlib.sha256(raw).hexdigest()

def floats(parts):
    values = list(map(float, parts))
    check(all(math.isfinite(x) and x >= 0 for x in values), 'nonfinite or negative measurement')
    return values

def quantiles(values):
    x = sorted(values)
    def pct(p):
        h = (len(x)-1)*p
        a = int(h)
        return x[a] + (h-a)*(x[math.ceil(h)]-x[a])
    return dict(min_us=x[0], median_us=st.median(x), p95_us=pct(.95), p99_us=pct(.99), max_us=x[-1])

def precision(peak, mean):
    check(0 < mean <= peak < TOL and mean*SLOTS >= peak*(1-1e-10), 'bad error range or mean')

def precision_summary(rows):
    # Every measurement has the same slot count. Apply -log2 after aggregating.
    peak = max(x['peak_error'] for x in rows)
    means = [x['mean_error'] for x in rows]
    avg = st.fmean(means)
    return dict(max_error=peak, mean_error=avg, max_error_bits=-math.log2(peak),
                mean_error_bits=-math.log2(avg), median_batch_mean_error_bits=-math.log2(st.median(means)))

def header(c, block):
    lo, end = LEVELS[c['preset']]
    level = c['input'] if c['input'] >= 0 else lo
    check(level >= lo and end-lo >= 2, 'invalid requested levels')
    return dict(preset='bootparam_'+c['preset']+'.json', slots=SLOTS, level_in=level,
                level_min=lo, level_out=end, n=c['count'], offset=c['offset']+block*c['count'],
                warm=c['warm'], mode=1)

def parse(text, cfg, job):
    # Parse in emission order so a repeated, omitted or misattributed row fails.
    check('FAILED' not in text and len(re.findall(r'\[\s*PASSED\s*\]\s+1 test\.',text)) == 1,
          'expected one passing GoogleTest result')
    records = [p for p in map(str.split, text.splitlines()) if p and p[0] in TOKENS]
    it = iter(records)
    def take(label, count):
        p = next(it, [])
        check(len(p)==count+1 and p[0]==label, f'expected {label} with {count} fields, saw {p[:4]}')
        return p[1:]
    h = header(cfg, job['round'])
    check(take('C5',9) == list(map(str,h.values())), 'configuration mismatch')
    check(take('DOMAIN5',1)==['complex'] and take('PROFILE6',3)==['full_complex']+KIND, 'wrong profile')
    levels = [h['level_in'], h['level_out'], h['level_out']-1, h['level_out']-2]
    records, trials, replays, sizes = [], [], [], set()
    for i in range(h['offset'],h['offset']+h['n']):
        for kind in (0,1):
            def row(label,n,extra=()):
                fields = take(label,n+2+len(extra))
                check(list(map(int,fields[:2+len(extra)]))==[i,kind,*extra], f'{label} order at input {i}, domain {kind}')
                return fields[2+len(extra):]
            peak, mean = floats(row('P6',2))
            precision(peak, mean)
            prep, sq, fin, all3, worst = floats(row('W5',5))
            times, sizes_here = [], []
            for o in range(3):
                de, dc, chk, nb = row('D5',4,(1,o))
                times.append(floats([de,dc,chk]))
                check(int(nb)>0 and int(nb)%4==0, 'invalid logical payload')
                sizes_here.append(int(nb))
            sizes.add(tuple(sizes_here))
            r = row('R5',9,(1,))
            us, *errors = floats(r[:1]+r[5:])
            check(us>0 and list(map(int,r[1:5]))==levels, 'bad bootstrap timing or level transition')
            records.append([i,kind,1,us,*levels,*errors])
            check(max(peak,*errors) <= worst < TOL and errors[0] <= peak,
                  'inconsistent component or complex errors')
            check(worst <= math.hypot(max(errors[:3]),errors[3])*(1+1e-10),
                  'complex error exceeds component bound')
            de, dc, chk = map(sum,zip(*times))
            # Output 2 (fourth power) is returned first. Others are diagnostics.
            check(prep > 0 and sq > 0 and prep+us+sq < fin < all3 and
                  prep+us+sq+sum(times[2]) <= fin+.1 and
                  sum(times[0])+sum(times[1]) <= all3-fin+.1,
                  'wall time ordering or containment failed')
            trials.append(dict(index=i,kind=KIND[kind],refresh_us=us,prepare_us=prep,squares_us=sq,
                               final_us=fin,all3_us=all3,decrypt3_us=de,decode3_us=dc,check3_us=chk,
                               bytes3=sum(sizes_here),peak_error=peak,mean_error=mean,all3_max_error=worst))
    check(len(sizes)==1, 'logical payload varied within a process')
    check(job['record']==dict(h,rows=records), 'raw log differs from trial JSON record')
    for k in range(3):
        group, us, peak, mean = take('G6',4)
        us, peak, mean = floats([us,peak,mean])
        check(int(group)==k and 0 < us < 1e6, 'bad replay order or duration')
        precision(peak,mean)
        replays.append(dict(group=k,index=trials[-1]['index'],replay_us=us,peak_error=peak,mean_error=mean,
                            same_precision_as_final_direct=(peak==trials[-1]['peak_error'] and mean==trials[-1]['mean_error'])))
    take('END5',0)
    check(next(it,None) is None,'extra records')
    return trials, replays

def config(data):
    c = data['config']
    check(data['commit']==COMMIT and c['mode']==1 and c['complex']==1 and c['slots']==SLOTS,
          'unexpected build or test mode')
    check(c['preset'] in LEVELS and all(type(c[k]) is int for k in ('count','rounds','offset','warm','input')),
          'bad preset or parameter type')
    check(0<c['rounds']<=100 and 0<c['count']<=4096 and 0<=c['offset'] and
          c['offset']+c['rounds']*c['count']<=100000 and 0<c['warm']<=100,'bad job dimensions')
    check(NAME.fullmatch(c['tag']) and c['reference'] in c['arms'] and
          all(NAME.fullmatch(n) for n in c['arms']),'bad tag or arm')
    check(c['arms'].keys()==data['lib_hashes'].keys() and
          all(SHA.fullmatch(h) for h in (data['preset_hash'],data['driver_hash'],*data['lib_hashes'].values())),
          'missing or malformed binary hashes')
    return c

def group(path, data, seen, logs):
    c = config(data)
    tag = c['tag']
    check(path.stem==tag,'filename and tag mismatch')
    arms = list(c['arms'])
    jobs, used, failures = {}, set(), []
    for job in data['jobs']:
        key = block, arm = job['round'],job['arm']
        check(arm in arms and type(block) is int and 0<=block<c['rounds'] and key not in jobs,
              'unknown or duplicate job')
        name = f'{tag}_{block:02}_{arm}.log'
        raw = logs[name]
        sha = digest(raw)
        check(sha==job['sha256'], f'{name} SHA-256 mismatch')
        used.add(name)
        if job['ok'] is False:
            failures.append(dict(log=name, reason=job.get('why','marked failed'),rc=job['rc']))
            jobs[key] = None
            continue
        check(job['ok'] is True and job['rc']==0, f'{name} invalid exit')
        check(sha not in seen, f'{name} duplicates another successful log')
        seen.add(sha)
        try:
            jobs[key] = parse(raw.decode(errors='replace'),c,job)
        except (ValueError, KeyError, TypeError) as exc:
            raise ValueError(f'{name}: {exc}') from exc
    # A prior failed arm can be absent from later blocks. Reject unreported holes.
    expected, failed = [], set()
    for b in range(c['rounds']):
        for arm in arms[b%len(arms):]+arms[:b%len(arms)]:
            if arm not in failed:
                expected.append((b,arm))
                if (b,arm) in jobs and jobs[b,arm] is None:
                    failed.add(arm)
        if c['reference'] in failed: break
    check(list(jobs)==expected, 'incomplete or misordered jobs')
    result = dict(tag=tag,config=c,commit=data['commit'],driver_hash=data['driver_hash'],
                  preset_hash=data['preset_hash'],lib_hashes=data['lib_hashes'],job_failures=failures,
                  hashes_checked=len(used),trial_groups=[],replay_groups=[],excluded_arms=[])
    observations, batches = [], []
    for arm in arms:
        series = [jobs.get((b,arm)) for b in range(c['rounds'])]
        if not all(series):
            result['excluded_arms'].append(arm)
            continue
        for b,(trials,reps) in enumerate(series):
            common = dict(tag=tag,arm=arm,block=b)
            observations.extend(dict(**common,**x) for x in trials)
            batches.extend(dict(**common,**x) for x in reps)
        for name in KIND:
            rows = [x for x in observations if x['arm']==arm and x['kind']==name]
            entry = dict(arm=arm,kind=name,blocks=len(series),n=len(rows),slots_per_refresh=SLOTS,
                         all3_max_error=max(x['all3_max_error'] for x in rows),**precision_summary(rows))
            entry['all3_max_error_bits'] = -math.log2(entry['all3_max_error'])
            entry['timings'] = {k:quantiles(x[k] for x in rows) for k in FIELDS}
            entry['block_medians_us'] = [st.median(x['refresh_us'] for x in rows if x['block']==b)
                                          for b in range(len(series))]
            check(len(rows)==len(series)*c['count'],'wrong trial count')
            result['trial_groups'].append(entry)
        subset = [x for x in batches if x['arm']==arm]
        result['replay_groups'].append(dict(arm=arm,blocks=len(series),batches=len(subset),
            launches_per_batch=10,checked_outputs=len(subset),
            matching_final_direct_precision=sum(x['same_precision_as_final_direct'] for x in subset),
            timing=quantiles(x['replay_us'] for x in subset),**precision_summary(subset)))
    return result,observations,batches,used

def load(root, tags):
    # Accept flat files or transfer envelopes containing {filename: text}.
    # Identical copies collapse by basename. Never choose between conflicts.
    docs, logs, labels = {}, {}, {}
    def add(name, payload, origin):
        if name.endswith('.log') and re.fullmatch(r'[A-Za-z0-9_-]+_\d\d_[A-Za-z0-9_-]+\.log',name):
            check(logs.setdefault(name,payload)==payload,'conflicting logs for '+name)
        elif name.endswith('.json'):
            obj = json.loads(payload)
            if not isinstance(obj,dict): return
            if 'jobs' in obj or ('config' in obj and 'lib_hashes' in obj):
                if tags and Path(name).stem not in tags: return
                check(docs.setdefault(name,obj)==obj, 'conflicting trial metadata for '+name)
                labels.setdefault(name,[]).append(origin)
            elif origin==name:
                for k,v in obj.items():
                    if k.endswith(('.log','.json')) and isinstance(v,str) and Path(k).name==k:
                        add(k,v.encode('utf-8'),name+'/'+k)
    for f in sorted(root.glob('*.json')):
        add(f.name,f.read_bytes(),f.name)
    for f in sorted(root.glob('*_??_*.log')):
        add(f.name,f.read_bytes(),f.name)
    check(docs,'no trial groups')
    if tags: check(set(tags)=={Path(x).stem for x in docs}, 'missing requested trial group')
    return docs,logs,labels

def write_table(dest, rows):
    if not rows:return
    with dest.open('x',newline='',encoding='utf-8') as f:
        w=csv.DictWriter(f,fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)

def audit(root,tags=(),csv_dir=None):
    docs,logs,labels = load(root,tags)
    results,obs,batches,summary,rep = [],[],[],[],[]
    seen,used = set(),set()
    for name,d in sorted(docs.items()):
        try:
            g,rows,rps,files = group(Path(name),d,seen,logs)
        except (ValueError,KeyError,TypeError) as exc:
            raise ValueError(f'{name}: {exc}') from exc
        check(not files&used, 'logs assigned to more than one group')
        used.update(files)
        g['sources'] = labels[name]
        results.append(g)
        obs.extend(rows)
        batches.extend(rps)
        for entry in g['trial_groups']:
            for metric, stats in entry['timings'].items():
                summary.append(dict(tag=g['tag'],metric=metric,**stats,**{
                    k:v for k,v in entry.items() if k not in ('timings','block_medians_us')}))
        for entry in g['replay_groups']:
            rep.append(dict(tag=g['tag'],**entry['timing'],**{k:v for k,v in entry.items() if k!='timing'}))
    orphans = sorted(name for name in logs.keys()-used if any(
        re.fullmatch(re.escape(g['tag'])+r'_\d\d_[A-Za-z0-9_-]+\.log',name) for g in results))
    check(not orphans,f'orphan logs for selected groups: {orphans}')
    if csv_dir:
        csv_dir.mkdir(exist_ok=True,parents=True)
        for filename,records in [('observations',obs),('summary',summary),('replays',batches),('replay_summary',rep)]:
            write_table(csv_dir/(filename+'.csv'),records)
    return dict(complete=not any(g['excluded_arms'] for g in results),
                validated_logs=len(seen),verified_log_hashes=len(used),
                primary_refreshes=len(obs),primary_output_slot_checks=len(obs)*3*SLOTS,
                replay_batches=len(batches),replay_launches=len(batches)*10,
                replay_outputs_checked=len(batches),
                notes=[
        'Counts exclude all incomplete arms. The same deterministic inputs recur across arms. Blocks count processes, not independently verified distinct keys.',
        'All timings are microseconds. Percentiles linearly interpolate at p*(n-1). Each primary observation is one synchronized graph refresh of 32,768 complex slots.',
        'final_us starts at encoding and ends after the fourth-power result check. all3_us includes two further diagnostic output checks. Setup, warmups and network are excluded.',
        'P6 reports absolute complex error for the immediate refresh only. Mean error pools equally sized slot batches. Bits are -log2 of the reported error, not security bits.',
        'all3_max_error is the maximum W5 absolute complex error across refresh and both post-refresh squares. W5 records no three-output mean.',
        'G6 times average ten launches per batch on the same last direct input. Only the last output was checked. Replay batches and precision are excluded from primary counts.',
        'The audit checks internal consistency and log hashes, not the binaries, actual hardware, uniqueness of keys or raw decoded values. Trial JSON summaries are not used.'
    ],groups=results)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('directory',type=Path)
    p.add_argument('--csv',type=Path,help='output folder for four CSV files, no overwriting')
    p.add_argument('--tag',action='append',default=[],help='include only this tag, repeat to select additional tags')
    args=p.parse_args()
    try:
        result=audit(args.directory,args.tag,args.csv)
        print(json.dumps(result,indent=2,allow_nan=False))
        return 0 if result['complete'] else 2
    except (OSError,ValueError,TypeError,KeyError,IndexError) as exc:
        print('Audit rejected input:',exc,file=sys.stderr)
        return 1
if __name__=='__main__':
    raise SystemExit(main())
