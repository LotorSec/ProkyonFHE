"""Make a self-contained, offline performance comparison from the bundled measurements."""
from pathlib import Path
import argparse, csv, json
ROOT=Path(__file__).resolve().parent


def records(name):
    return [json.loads(line) for line in (ROOT/'gpu'/'evidence'/name).read_text().splitlines()]


def extract():
    out={}
    def put(key, release, new):
        if len(release)!=len(new) or min(release+new)<=0:
            raise ValueError(key)
        out[key]=[release,new]
    with (ROOT/'refresh/tables/observations.csv').open(newline='') as f:
        rows=[r for r in csv.DictReader(f) if r['tag']=='repeat']
    for group,kind in [('computed','computed_box'),('circle','direct_unit_circle')]:
        for metric in ('refresh_us','all3_us'):
            def seq(arm):
                return [float(r[metric])/1000 for r in rows if r['arm']==arm and r['kind']==kind]
            put(group+'_'+metric,seq('control'),seq('v7'))
    data=[d for d in records('confirm.json.ndjson') if d['kind']=='performance']
    def matched(arm):
        return [q[2] for d in data for q in d[arm]['benchmark']['matched_ms']]
    put('resident',matched('base'),matched('candidate'))
    for file,key,threads in [('extended','sustained',16),('follow','short',16),('cycles','eight',8),('cycles','sixteen',16)]:
        measurements=records(file+'.ndjson')
        def times(arm):
            return [v for j in measurements if j['arm']==arm+'-'+str(threads) for v in j['r']['cycle_total_ms']]
        put(key,times('base'),times('dev'))
    cpu=json.loads((ROOT/'cpu/results/results.json').read_text())
    def service(arm):
        return [r[arm]['latency_us']/1000 for r in cpu['rounds']]
    put('cpu',service('release'),service('candidate'))
    return out


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--check',action='store_true')
    a=p.parse_args()
    page=(ROOT/'dashboard.template').read_text().replace('@@VALUES@@',json.dumps(extract(),allow_nan=False,separators=(',',':')))
    dest=ROOT/'ProkyonFHE-Results.html'
    if a.check:
        if page!=dest.read_text():raise ValueError('Dashboard differs from source data')
        print('Dashboard verified against archived measurements.')
    else:
        dest.write_text(page)
