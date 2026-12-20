"""Rebuild archived tables from raw logs. No GPU, network, or key material needed."""
import csv
import hashlib
import json
import re
import statistics
import tempfile
from pathlib import Path

from audit6 import audit

ROOT = Path(__file__).resolve().parent
PRESET = '1445bc851163c2635242b2ccd4d3022dd388d3a6dbb7d0b6368602f68ae1581d'
DESIGN = {
    'screen': ('choices.json', ['control','v0','v1','v2','v4','v3','v7'], 48000, 8, 1),
    'repeat': ('choices.json', ['control','v7'], 48100, 32, 3),
    'optionsrun': ('options.json', ['selected','twin1','twin2','lighter'], 49000, 8, 1)
}


def require(ok, why):
    if not ok:
        raise ValueError(why)


def check(root=ROOT):
    folder = root / 'evidence'
    with tempfile.TemporaryDirectory() as td:
        fresh = Path(td)
        report = audit(folder, tags=list(DESIGN), csv_dir=fresh)
        require(report['complete'] and report['verified_log_hashes'] == 17, 'incomplete raw data')
        require(report['primary_refreshes'] == 560 and report['primary_output_slot_checks'] == 55050240,
                'unexpected number of calls or slot checks')
        require(report == json.loads((root/'breakdown.json').read_text()), 'audit JSON disagrees')
        for name in ('observations', 'summary', 'replays', 'replay_summary'):
            path = fresh / (name+'.csv')
            require(path.read_bytes() == (root/'tables'/path.name).read_bytes(), name+' table mismatch')
        with (fresh/'observations.csv').open(newline='') as f:
            obs = list(csv.DictReader(f))
    digests = {p:h for h,p in (s.split() for s in (folder/'hashes.txt').read_text().splitlines())}
    for path in (root/'driver6.cpp', folder/'choices.json'):
        require(hashlib.sha256(path.read_bytes()).hexdigest() == digests[path.name], path.name)
    require((folder/'pick.txt').read_text().strip() == 'v7', 'unexpected selection')
    choices = json.loads((folder/'choices.json').read_text())
    options = json.loads((folder/'options.json').read_text())
    require(options['selected'] == choices['v7'], 'different follow-up baseline')
    for group in report['groups']:
        tag, cfg = group['tag'], group['config']
        source, names, offset, n, rounds = DESIGN[tag]
        template = json.loads((folder/source).read_text())
        require(cfg['arms_file'] == source and list(cfg['arms']) == names and cfg['reference'] == names[0],
                'wrong trial arms')
        require((cfg['offset'],cfg['count'],cfg['rounds']) == (offset,n,rounds), 'design')
        require((cfg['host_decode'],cfg['host_threads'],cfg['warm'],cfg['input']) == ('fast','8',5,-1),
                'host setup')
        require(group['driver_hash'] == digests['cheddar/build/prokyon_refresh'], 'driver digest')
        require(cfg['preset']=='35_stc_first' and group['preset_hash']==PRESET, 'preset')
        for name, arm in cfg['arms'].items():
            require(template[name]==arm, 'arm settings')
            require(group['lib_hashes'][name]==digests[arm['lib']+'/libcheddar.so'], 'library digest')
        for r in group['trial_groups']:
            require(0 < r['all3_max_error'] < .001 and r['slots_per_refresh']==32768, 'accuracy')
        if tag == 'screen':
            slower = {arm:max(r['timings']['refresh_us']['median_us'] for r in group['trial_groups']
                              if r['arm']==arm) for arm in names[1:]}
            require(min(slower, key=slower.get)=='v7', 'screen choice')
    for arm,nodes,mib in [('control',1025,711),('v7',1022,691)]:
        for i in range(3):
            log=(folder/f'repeat_{i:02}_{arm}.log').read_text()
            got=re.findall(r'^VR5_SCRATCH policy=2 bytes=(\d+) .*?nodes=(\d+)$',log,re.M)
            require(got==[(str(mib*2**20),str(nodes))], 'scratch or graph mismatch')
    print('Rebuilt all four tables. 17 valid logs, 560 refreshes, 55,050,240 slot checks.')
    print('Peak error', max(float(x['all3_max_error']) for x in obs))
    print('Under 5.895 ms', sum(float(x['refresh_us'])<5895 for x in obs), 'of',len(obs))
    for kind in ('computed_box','direct_unit_circle'):
        def timings(arm):
            return {(r['block'],r['index']):float(r['refresh_us']) for r in obs
                    if (r['tag'],r['kind'],r['arm']) == ('repeat',kind,arm)}
        a,b=timings('control'),timings('v7')
        require(len(a)==96 and a.keys()==b.keys(), 'unmatched trials')
        x,y=statistics.median(a.values()),statistics.median(b.values())
        print(f'{kind} {x:.3f} -> {y:.3f} us, saved {(1-y/x)*100:.3f}%, '
              f'faster on {sum(b[i]<a[i] for i in a)}/96, gap {y-5895:.3f} us')


if __name__=='__main__':
    check()
