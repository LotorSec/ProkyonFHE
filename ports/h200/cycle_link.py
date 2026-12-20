"""Compile the driver using the same compiler options and link order as Cheddar boot_test."""
from pathlib import Path
import subprocess,shlex,json
base=Path('cheddar/build').resolve()
origin=Path('cheddar/unittest/Bootstrapping.cpp').resolve()
driver=Path('cycle_driver.cpp').resolve()
obj=base/'driver_cycle5.o'
target=base/'cycle5'
cmd,=[r for r in json.loads((base/'compile_commands.json').read_text()) if Path(r['file']).resolve()==origin]
compile=shlex.split(cmd['command'])
compile[compile.index(str(origin))]=str(driver)
source_obj=compile[compile.index('-o')+1]
compile[compile.index('-o')+1]=str(obj)
compile.extend(['-I'+str(origin.parent),'-ffp-contract=off'])
subprocess.run(compile,cwd=base,check=True)
link=shlex.split(subprocess.check_output(['ninja','-t','commands','boot_test'],cwd=base,text=True).strip().splitlines()[-1])
if link[:2]==[':','&&']:link=link[2:]
if link[-2:]==['&&',':']:link=link[:-2]
assert '&&' not in link,link
link[link.index(source_obj)]=str(obj)
link[link.index('-o')+1]=str(target)
subprocess.run(link,cwd=base,check=True)
print(target)
