"""Create a separate patched library, with a separate unmodified release control."""
from pathlib import Path
import json,copy,subprocess,os
from prepare import SOURCE, overlay
from queue_options import updates
p=Path('cheddar')/SOURCE
files=updates()+[(p,overlay(p.read_text()))]
for path,change in files:path.write_text(change)
subprocess.run(['cmake','--build','cheddar/build','--target','cheddar','-j',os.getenv('JOBS','8')],check=True)
import shutil
Path('parallel').mkdir()
shutil.copy2('cheddar/build/libcheddar.so','parallel/libcheddar.so')
arms={'control':json.loads(Path('arms.json').read_text())['combined']}
for i in [0,1,2,4,3,7]:
    a=copy.deepcopy(arms['control'])
    a['lib']='parallel'
    a['env']['VR7_SURGE']=i
    arms['v'+str(i)]=a
Path('choices.json').write_text(json.dumps(arms,indent=2)+'\n')
