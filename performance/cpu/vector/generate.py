"""Vectorize independent output blocks from the pinned SEAL reference sources.
Preserve the original root operation, parameter layout, schedules and rounds.
Generated code is opt-in and is not installed in the SEAL package.
"""
from pathlib import Path
import hashlib,sys
src=Path(sys.argv[1])
def read(name,digest):
    b=(src/name).read_bytes()
    if hashlib.sha256(b).hexdigest()!=digest: raise ValueError('Unexpected SEAL source '+name)
    return b.decode()
b=read('blake2b.c','e2bf9872a8f0a51711b765936d420a7f8c34797db4d938948c24f2ddbc1dc588')
x=read('blake2xb.c','575728761e7d719792927de42141b9f2c2e5776f665cddedd3b3489bb5f995f1')
defs=b[:b.index('static void blake2b_set_lastnode')]+x[:x.index('#include')]
defs+=b[b.index('#define G('):b.index('static void blake2b_compress(')]
rounds=b[b.index('  ROUND( 0 );'):b.index('  ROUND( 11 );')+len('  ROUND( 11 );')]
params=x[x.index('  /* Set common block'):x.index('  for (i = 0; outlen > 0; ++i)')]
out=Path(__file__).with_name("parallel.c.in").read_text()
for name,val in (('DEFS',defs),('ROUNDS',rounds),('PARAMS',params)):
    if out.count('@'+name+'@')!=1: raise ValueError(name)
    out=out.replace('@'+name+'@',val)
Path(sys.argv[2]).write_text(out)
