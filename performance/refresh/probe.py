"""Explore work distribution separately from the initial screen."""
from pathlib import Path
import copy,json
first=Path("pick.txt").read_text().strip()
cfg=json.loads(Path("choices.json").read_text())
out={'control':cfg['control'],'selected':cfg[first]}
for name,settings in [
    ('lighter',{'VR7_NEST':3}),
    ('stride',{'VR7_ROW':11,'VR7_JOIN':1}),
    ('rotation',{'VR7_ROT':1}),
    ('twin2',{'VR7_TWIN':2}),
    ('twin1',{'VR7_TWIN':1}),
    ('r2',{'VR7_JOIN':1,'VR7_NEST':3}),
    ('layout',{'VR7_LAYOUT':0}),
]:
    a=copy.deepcopy(cfg[first])
    a["env"].update(settings)
    out[name]=a
Path("options.json").write_text(json.dumps(out,indent=2)+'\n')
