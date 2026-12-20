"""Freeze the lowest slower-domain median. No confirmation offset is used here."""
import json,statistics as s
from pathlib import Path
data=json.loads(Path('screen.json').read_text())
assert len(data['jobs'])==7
t={}
for j in data['jobs']:
    assert j['ok'] and j['round']==0
    r=j['record']['rows']
    assert len(r)==16
    v=[s.median(a[3] for a in r if a[1]==k) for k in (0,1)]
    if j['arm']!='control':t[j['arm']]=max(v)
name=min(t,key=t.get)
print('Selected',name,t[name],flush=True)
Path('pick.txt').write_text(name+'\n')
